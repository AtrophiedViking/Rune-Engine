#include "ColliderRenderer.h"
#include "../VulkanRenderer.h"
#include "ShaderUtils.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "Assets/AssetRegistry.h"
#include "Application-Client.h"
#include "Physics/PhysicsColliderUtils.h"
#include "log/log.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Rune
{
	namespace
	{
		struct ColliderPushConstants
		{
			glm::mat4 ViewProjection{ 1.0f };
		};

		glm::vec4 MotionColorGet(RigidBodyType type)
		{
			switch (type)
			{
			case RigidBodyType::Static: return { 0.25f, 0.95f, 0.45f, 1.0f };
			case RigidBodyType::Kinematic: return { 0.25f, 0.75f, 1.0f, 1.0f };
			case RigidBodyType::Dynamic:
			default: return { 1.0f, 0.62f, 0.18f, 1.0f };
			}
		}

		glm::vec4 ConstraintColorGet(ConstraintType type)
		{
			switch (type)
			{
			case ConstraintType::Point: return { 0.25f, 0.95f, 0.95f, 1.0f };
			case ConstraintType::Hinge: return { 1.0f, 0.35f, 0.85f, 1.0f };
			case ConstraintType::Slider: return { 0.55f, 1.0f, 0.35f, 1.0f };
			case ConstraintType::SwingTwist: return { 0.35f, 1.0f, 0.85f, 1.0f };
			case ConstraintType::Fixed:
			default: return { 1.0f, 0.92f, 0.25f, 1.0f };
			}
		}

		template <typename AppendLine>
		void EmitBox(AppendLine&& emit, const glm::vec3& halfExtent)
		{
			const glm::vec3 corners[8] = {
				{ -halfExtent.x, -halfExtent.y, -halfExtent.z },
				{  halfExtent.x, -halfExtent.y, -halfExtent.z },
				{  halfExtent.x,  halfExtent.y, -halfExtent.z },
				{ -halfExtent.x,  halfExtent.y, -halfExtent.z },
				{ -halfExtent.x, -halfExtent.y,  halfExtent.z },
				{  halfExtent.x, -halfExtent.y,  halfExtent.z },
				{  halfExtent.x,  halfExtent.y,  halfExtent.z },
				{ -halfExtent.x,  halfExtent.y,  halfExtent.z }
			};
			constexpr int edges[12][2] = {
				{ 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
				{ 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
				{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }
			};
			for (const auto& edge : edges)
				emit(corners[edge[0]], corners[edge[1]]);
		}

		template <typename AppendLine>
		void EmitCircle(AppendLine&& emit, float radius, int plane, float yOffset = 0.0f, int segments = 32)
		{
			constexpr float twoPi = 6.28318530718f;
			glm::vec3 previous{};
			for (int i = 0; i <= segments; ++i)
			{
				const float angle = twoPi * static_cast<float>(i) / static_cast<float>(segments);
				const float c = std::cos(angle) * radius;
				const float s = std::sin(angle) * radius;
				glm::vec3 point{};
				switch (plane)
				{
				case 0: point = { c, s, 0.0f }; break;       // XY
				case 1: point = { c, yOffset, s }; break;    // XZ
				case 2: point = { 0.0f, c + yOffset, s }; break; // YZ
				default: break;
				}
				if (i > 0)
					emit(previous, point);
				previous = point;
			}
		}

		template <typename AppendLine>
		void EmitSphere(AppendLine&& emit, float radius)
		{
			EmitCircle(emit, radius, 0);
			EmitCircle(emit, radius, 1);
			EmitCircle(emit, radius, 2);
		}

		template <typename AppendLine>
		void EmitCapsule(AppendLine&& emit, float radius, float halfCylinder)
		{
			EmitCircle(emit, radius, 1, halfCylinder);
			EmitCircle(emit, radius, 1, -halfCylinder);

			constexpr int verticals = 8;
			constexpr float twoPi = 6.28318530718f;
			for (int i = 0; i < verticals; ++i)
			{
				const float angle = twoPi * static_cast<float>(i) / static_cast<float>(verticals);
				const float x = std::cos(angle) * radius;
				const float z = std::sin(angle) * radius;
				emit({ x, -halfCylinder, z }, { x, halfCylinder, z });
			}

			constexpr int arcSegments = 16;
			constexpr float pi = 3.14159265359f;
			for (int plane = 0; plane < 2; ++plane)
			{
				glm::vec3 previous{};
				for (int i = 0; i <= arcSegments; ++i)
				{
					const float phi = pi * static_cast<float>(i) / static_cast<float>(arcSegments);
					const float radial = std::cos(phi) * radius;
					const float vertical = std::sin(phi) * radius;
					const glm::vec3 top = plane == 0
						? glm::vec3(radial, halfCylinder + vertical, 0.0f)
						: glm::vec3(0.0f, halfCylinder + vertical, radial);
					const glm::vec3 bottom = plane == 0
						? glm::vec3(radial, -halfCylinder - vertical, 0.0f)
						: glm::vec3(0.0f, -halfCylinder - vertical, radial);
					if (i > 0)
					{
						emit(previous, top);
						emit({ previous.x, -previous.y, previous.z }, bottom);
					}
					previous = top;
				}
			}
		}
	}

	ColliderRenderer::ColliderRenderer(Renderer& renderer) : m_Renderer(renderer)
	{
	}

	ColliderRenderer::~ColliderRenderer()
	{
		Destroy();
	}

	bool ColliderRenderer::EnsureCreated(VkRenderPass renderPass, VkFormat colorFormat)
	{
		if (m_Pipeline != VK_NULL_HANDLE && m_RenderPass == renderPass && m_ColorFormat == colorFormat)
			return true;

		Destroy();
		m_RenderPass = renderPass;
		m_ColorFormat = colorFormat;
		if (m_RenderPass == VK_NULL_HANDLE)
			return false;

		const std::vector<std::uint32_t> vertexCode = LoadSPIRV(ShaderPathGet("ColliderVertex.spv"));
		const std::vector<std::uint32_t> fragmentCode = LoadSPIRV(ShaderPathGet("ColliderFragment.spv"));
		if (vertexCode.empty() || fragmentCode.empty())
		{
			RUNE_ERROR("Collider renderer: missing collider shaders");
			return false;
		}

		const VkDevice device = m_Renderer.LogicalDeviceGet();
		const VkShaderModule vertexModule = CreateShaderModule(m_Renderer, vertexCode);
		const VkShaderModule fragmentModule = CreateShaderModule(m_Renderer, fragmentCode);
		if (vertexModule == VK_NULL_HANDLE || fragmentModule == VK_NULL_HANDLE)
		{
			if (vertexModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, vertexModule, nullptr);
			if (fragmentModule != VK_NULL_HANDLE)
				vkDestroyShaderModule(device, fragmentModule, nullptr);
			return false;
		}

		VkPushConstantRange pushConstantRange{};
		pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
		pushConstantRange.offset = 0;
		pushConstantRange.size = sizeof(ColliderPushConstants);

		VkPipelineLayoutCreateInfo layoutInfo{};
		layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		layoutInfo.pushConstantRangeCount = 1;
		layoutInfo.pPushConstantRanges = &pushConstantRange;
		if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &m_PipelineLayout) != VK_SUCCESS)
		{
			vkDestroyShaderModule(device, vertexModule, nullptr);
			vkDestroyShaderModule(device, fragmentModule, nullptr);
			RUNE_ERROR("Collider renderer: failed to create pipeline layout");
			return false;
		}

		VkPipelineShaderStageCreateInfo shaderStages[2]{};
		shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStages[0].module = vertexModule;
		shaderStages[0].pName = "main";
		shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		shaderStages[1].module = fragmentModule;
		shaderStages[1].pName = "main";

		VkVertexInputBindingDescription vertexBinding{};
		vertexBinding.binding = 0;
		vertexBinding.stride = sizeof(LineVertex);
		vertexBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

		VkVertexInputAttributeDescription vertexAttributes[2]{};
		vertexAttributes[0] = { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(LineVertex, Position) };
		vertexAttributes[1] = { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(LineVertex, Color) };

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = 1;
		vertexInput.pVertexBindingDescriptions = &vertexBinding;
		vertexInput.vertexAttributeDescriptionCount = 2;
		vertexInput.pVertexAttributeDescriptions = vertexAttributes;

		VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

		VkPipelineViewportStateCreateInfo viewportState{};
		viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewportState.viewportCount = 1;
		viewportState.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rasterizer{};
		rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
		rasterizer.cullMode = VK_CULL_MODE_NONE;
		rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizer.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisampling{};
		multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		// Collider wireframes are an editor overlay: always visible, no depth writes.
		VkPipelineDepthStencilStateCreateInfo depthStencil{};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depthStencil.depthTestEnable = VK_FALSE;
		depthStencil.depthWriteEnable = VK_FALSE;
		depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
		depthStencil.stencilTestEnable = VK_FALSE;

		VkPipelineColorBlendAttachmentState colorBlendAttachment{};
		colorBlendAttachment.colorWriteMask = 0xF;
		colorBlendAttachment.blendEnable = VK_FALSE;
		VkPipelineColorBlendStateCreateInfo colorBlending{};
		colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlending.attachmentCount = 1;
		colorBlending.pAttachments = &colorBlendAttachment;

		const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamicState{};
		dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamicState.dynamicStateCount = 2;
		dynamicState.pDynamicStates = dynamicStates;

		VkGraphicsPipelineCreateInfo pipelineInfo{};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.stageCount = 2;
		pipelineInfo.pStages = shaderStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewportState;
		pipelineInfo.pRasterizationState = &rasterizer;
		pipelineInfo.pMultisampleState = &multisampling;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlending;
		pipelineInfo.pDynamicState = &dynamicState;
		pipelineInfo.layout = m_PipelineLayout;
		pipelineInfo.renderPass = m_RenderPass;
		pipelineInfo.subpass = 0;
		pipelineInfo.basePipelineIndex = -1;

		const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_Pipeline);
		vkDestroyShaderModule(device, vertexModule, nullptr);
		vkDestroyShaderModule(device, fragmentModule, nullptr);
		if (result != VK_SUCCESS)
		{
			RUNE_ERROR("Collider renderer: failed to create pipeline: {}", static_cast<int32_t>(result));
			return false;
		}
		return true;
	}

	bool ColliderRenderer::EnsureBuffer(std::size_t vertexCount)
	{
		if (m_VertexBuffer != VK_NULL_HANDLE && m_VertexCapacity >= vertexCount)
			return true;

		VmaAllocator allocator = m_Renderer.AllocatorGet();
		if (m_VertexBuffer != VK_NULL_HANDLE)
		{
			if (m_Renderer.LogicalDeviceGet() != VK_NULL_HANDLE)
				vkDeviceWaitIdle(m_Renderer.LogicalDeviceGet());
			vmaDestroyBuffer(allocator, m_VertexBuffer, m_VertexAllocation);
			m_VertexBuffer = VK_NULL_HANDLE;
			m_VertexAllocation = VK_NULL_HANDLE;
			m_VertexMapped = nullptr;
			m_VertexCapacity = 0;
		}

		std::uint32_t capacity = (std::max)(std::uint32_t{ 4096 }, m_VertexCapacity ? m_VertexCapacity * 2 : 0u);
		while (capacity < vertexCount)
			capacity *= 2;

		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = static_cast<VkDeviceSize>(capacity) * sizeof(LineVertex);
		bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
		bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocationInfo{};
		allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mappedInfo{};
		CheckVulkan(vmaCreateBuffer(allocator, &bufferInfo, &allocationInfo,
			&m_VertexBuffer, &m_VertexAllocation, &mappedInfo), "Create collider debug vertex buffer");
		m_VertexMapped = mappedInfo.pMappedData;
		m_VertexCapacity = capacity;
		return true;
	}

	void ColliderRenderer::BuildGeometry(const Scene& scene, const PhysicsDebugSettings& settings)
	{
		m_Vertices.clear();
		if (!settings.Enabled)
			return;

		const Registry& registry = scene.RegistryGet();
		const AssetRegistry& assets = Application::Get().AssetRegistryGet();
		ColliderPoseCache poseCache;
		if (settings.Colliders)
		{
			registry.EachEntity([&](EntityId entity) {
				const auto* body = registry.TryGet<RigidBodyComponent>(entity);
				if (!body || !body->Enabled)
					return;

				for (std::size_t colliderIndex = 0; colliderIndex < body->Colliders.size(); ++colliderIndex)
				{
					const ColliderData& collider = body->Colliders[colliderIndex];
					if (!collider.Enabled)
						continue;
					if (collider.Target == ColliderTarget::Bone && !settings.BoneColliders)
						continue;
					// Ragdoll mode skips the entity compound body; the skeleton
					// colliders are the active simulation shapes.
					if (body->Ragdoll && collider.Target == ColliderTarget::Entity)
						continue;

					const glm::mat4 colliderWorld = PhysicsColliderWorldTransformGet(scene, assets, entity, colliderIndex, &poseCache);
					const glm::vec4 color = collider.Target == ColliderTarget::Bone
						? glm::vec4{ 0.78f, 0.42f, 1.0f, 1.0f }
						: MotionColorGet(body->Motion);

					auto appendLine = [&](const glm::vec3& localA, const glm::vec3& localB) {
						m_Vertices.push_back({ glm::vec3(colliderWorld * glm::vec4(localA, 1.0f)), color });
						m_Vertices.push_back({ glm::vec3(colliderWorld * glm::vec4(localB, 1.0f)), color });
					};

					switch (collider.Shape)
					{
					case ColliderType::Sphere:
						EmitSphere(appendLine, (std::max)(0.01f, collider.Radius));
						break;
					case ColliderType::Capsule:
					{
						const float radius = (std::max)(0.01f, collider.Radius);
						const float halfHeight = (std::max)(radius + 0.01f, collider.Height * 0.5f);
						const float halfCylinder = (std::max)(0.01f, halfHeight - radius);
						EmitCapsule(appendLine, radius, halfCylinder);
						break;
					}
					case ColliderType::Box:
					default:
					{
						const glm::vec3 halfExtent = glm::max(collider.ShapeSize * 0.5f, glm::vec3(0.005f));
						EmitBox(appendLine, halfExtent);
						break;
					}
					}
				}
			});
		}
		if (!settings.Constraints)
			return;

		// Draw physics constraints: anchor markers, connecting line and the
		// hinge/slider axis. Anchors resolve through the same evaluated bone pose
		// as the colliders, so they follow animated and ragdoll skeletons.
		auto appendWorld = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec4& color) {
			m_Vertices.push_back({ a, color });
			m_Vertices.push_back({ b, color });
		};
		auto emitCross = [&](const glm::vec3& point, float size, const glm::vec4& color) {
			appendWorld(point - glm::vec3(size, 0.0f, 0.0f), point + glm::vec3(size, 0.0f, 0.0f), color);
			appendWorld(point - glm::vec3(0.0f, size, 0.0f), point + glm::vec3(0.0f, size, 0.0f), color);
			appendWorld(point - glm::vec3(0.0f, 0.0f, size), point + glm::vec3(0.0f, 0.0f, size), color);
		};

		registry.EachEntity([&](EntityId entity) {
			const auto* body = registry.TryGet<RigidBodyComponent>(entity);
			if (!body || !body->Enabled)
				return;

			for (const PhysicsConstraint& constraint : body->Constraints)
			{
				if (!constraint.Enabled ||
					constraint.BodyA.Entity == InvalidEntityId ||
					constraint.BodyB.Entity == InvalidEntityId ||
					!registry.Alive(constraint.BodyA.Entity) ||
					!registry.Alive(constraint.BodyB.Entity))
					continue;

				const glm::mat4 bodyA = PhysicsBodyWorldTransformGet(scene, assets, constraint.BodyA, &poseCache);
				const glm::mat4 bodyB = PhysicsBodyWorldTransformGet(scene, assets, constraint.BodyB, &poseCache);
				const glm::vec3 anchorA = glm::vec3(bodyA * glm::vec4(constraint.LocalAnchorA, 1.0f));
				const glm::vec3 anchorB = glm::vec3(bodyB * glm::vec4(constraint.LocalAnchorB, 1.0f));
				const glm::vec4 color = ConstraintColorGet(constraint.Type);
				if (glm::dot(anchorB - anchorA, anchorB - anchorA) > 0.000001f)
					appendWorld(anchorA, anchorB, color);
				emitCross(anchorA, 0.06f, color);
				emitCross(anchorB, 0.06f, color);

				if (!settings.ConstraintAxes)
					continue;
				if (constraint.Type == ConstraintType::Hinge ||
					constraint.Type == ConstraintType::Slider ||
					constraint.Type == ConstraintType::SwingTwist)
				{
					const glm::vec3 axisWorld = glm::vec3(bodyA * glm::vec4(constraint.Axis, 0.0f));
					const float axisLength = glm::length(axisWorld);
					if (axisLength > 0.000001f)
					{
						const glm::vec3 axis = axisWorld / axisLength;
						appendWorld(anchorA, anchorA + axis * 0.35f, color);
						if (constraint.Type == ConstraintType::SwingTwist)
						{
							const float coneAngle = glm::radians(glm::clamp(constraint.ConeAngle, 0.0f, 180.0f));
							const float coneRadius = 0.18f * glm::sin(coneAngle);
							const float coneLength = 0.18f * glm::cos(coneAngle);
							glm::vec3 reference = glm::vec3(bodyA * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
							reference -= axis * glm::dot(reference, axis);
							if (glm::length(reference) < 0.0001f)
							{
								reference = glm::vec3(bodyA * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
								reference -= axis * glm::dot(reference, axis);
							}
							if (glm::length(reference) > 0.0001f)
							{
								reference = glm::normalize(reference);
								const glm::vec3 tangent = glm::normalize(glm::cross(axis, reference));
								glm::vec3 previous = anchorA + axis * coneLength + reference * coneRadius;
								constexpr int segments = 16;
								for (int segment = 1; segment <= segments; ++segment)
								{
									const float angle = 6.28318530718f * static_cast<float>(segment) / segments;
									const glm::vec3 point = anchorA + axis * coneLength +
										reference * (glm::cos(angle) * coneRadius) +
										tangent * (glm::sin(angle) * coneRadius);
									appendWorld(previous, point, color);
									previous = point;
								}
							}
						}
					}
				}
			}
		});
	}

	void ColliderRenderer::Prepare(const Scene& scene, const PhysicsDebugSettings& settings)
	{
		m_UploadedVertexCount = 0;
		if (m_Pipeline == VK_NULL_HANDLE || !settings.Enabled)
			return;

		BuildGeometry(scene, settings);
		if (m_Vertices.empty())
			return;
		if (!EnsureBuffer(m_Vertices.size()))
			return;

		const VkDeviceSize bytes = static_cast<VkDeviceSize>(m_Vertices.size()) * sizeof(LineVertex);
		std::memcpy(m_VertexMapped, m_Vertices.data(), static_cast<std::size_t>(bytes));
		(void)vmaFlushAllocation(m_Renderer.AllocatorGet(), m_VertexAllocation, 0, bytes);
		m_UploadedVertexCount = static_cast<std::uint32_t>(m_Vertices.size());
	}

	bool ColliderRenderer::Render(VkCommandBuffer commandBuffer, const glm::mat4& viewProjection) const
	{
		if (m_Pipeline == VK_NULL_HANDLE || commandBuffer == VK_NULL_HANDLE || m_UploadedVertexCount == 0)
			return false;

		const ColliderPushConstants pushConstants{ viewProjection };
		vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Pipeline);
		vkCmdPushConstants(commandBuffer, m_PipelineLayout, VK_SHADER_STAGE_VERTEX_BIT,
			0, sizeof(pushConstants), &pushConstants);
		const VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(commandBuffer, 0, 1, &m_VertexBuffer, &offset);
		vkCmdDraw(commandBuffer, m_UploadedVertexCount, 1, 0, 0);
		return true;
	}

	void ColliderRenderer::Destroy()
	{
		VkDevice device = m_Renderer.LogicalDeviceGet();
		VmaAllocator allocator = m_Renderer.AllocatorGet();
		if (device != VK_NULL_HANDLE)
			vkDeviceWaitIdle(device);

		if (m_VertexBuffer != VK_NULL_HANDLE)
		{
			vmaDestroyBuffer(allocator, m_VertexBuffer, m_VertexAllocation);
			m_VertexBuffer = VK_NULL_HANDLE;
			m_VertexAllocation = VK_NULL_HANDLE;
			m_VertexMapped = nullptr;
			m_VertexCapacity = 0;
		}
		if (m_Pipeline != VK_NULL_HANDLE)
		{
			vkDestroyPipeline(device, m_Pipeline, nullptr);
			m_Pipeline = VK_NULL_HANDLE;
		}
		if (m_PipelineLayout != VK_NULL_HANDLE)
		{
			vkDestroyPipelineLayout(device, m_PipelineLayout, nullptr);
			m_PipelineLayout = VK_NULL_HANDLE;
		}
		m_RenderPass = VK_NULL_HANDLE;
		m_ColorFormat = VK_FORMAT_UNDEFINED;
		m_UploadedVertexCount = 0;
		m_Vertices.clear();
	}
}
