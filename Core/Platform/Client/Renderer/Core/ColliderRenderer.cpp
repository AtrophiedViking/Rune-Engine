#include "ColliderRenderer.h"
#include "../VulkanRenderer.h"
#include "ShaderUtils.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "Assets/AssetRegistry.h"
#include "Animation/AnimationSampler.h"
#include "Application-Client.h"
#include "Physics/PhysicsColliderUtils.h"
#include "Physics/PhysicsSolverUtils.h"
#include "ECS/TransformUtils.h"
#include "log/log.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

#include <Jolt/Jolt.h>
JPH_SUPPRESS_WARNINGS
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>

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
		const bool selectionOnly = settings.SelectionOnly;
		const bool hasSelection = selectionOnly &&
			settings.SelectedEntity != InvalidEntityId &&
			settings.SelectedBone >= 0;
		const auto referencesSelectedBone = [&](const PhysicsBodyRef& ref) {
			return ref.IsBone() &&
				ref.Entity == settings.SelectedEntity &&
				ref.SkeletonSlot == settings.SelectedSkeletonSlot &&
				ref.BoneIndex == settings.SelectedBone;
		};

		auto appendWorld = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec4& color) {
			m_Vertices.push_back({ a, color });
			m_Vertices.push_back({ b, color });
		};
		auto emitCross = [&](const glm::vec3& point, float size, const glm::vec4& color) {
			appendWorld(point - glm::vec3(size, 0.0f, 0.0f), point + glm::vec3(size, 0.0f, 0.0f), color);
			appendWorld(point - glm::vec3(0.0f, size, 0.0f), point + glm::vec3(0.0f, size, 0.0f), color);
			appendWorld(point - glm::vec3(0.0f, 0.0f, size), point + glm::vec3(0.0f, 0.0f, size), color);
		};

		if (settings.Bones)
		{
			const glm::vec4 jointColor{ 0.72f, 0.80f, 0.90f, 1.0f };
			const glm::vec4 controlColor{ 0.20f, 0.90f, 1.0f, 1.0f };
			const glm::vec4 selectedColor{ 1.0f, 0.86f, 0.25f, 1.0f };
			const glm::vec4 ikColor{ 1.0f, 0.35f, 0.75f, 1.0f };
			const glm::vec4 railColor{ 1.0f, 0.75f, 0.25f, 1.0f };
			const glm::vec4 springColor{ 0.35f, 1.0f, 0.45f, 1.0f };
			const glm::vec4 socketColor{ 0.30f, 1.0f, 0.55f, 1.0f };
			const glm::vec4 rigConstraintColor{ 0.35f, 0.75f, 1.0f, 1.0f };
			registry.EachEntity([&](EntityId entity) {
				if (selectionOnly && entity != settings.SelectedEntity)
					return;
				const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
				const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
				if (!model)
					return;
				const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
				for (int slot = 0; slot < static_cast<int>(model->skeletonIds.size()); ++slot)
				{
					if (selectionOnly && settings.SelectedSkeletonSlot >= 0 && slot != settings.SelectedSkeletonSlot)
						continue;
					const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(slot)];
					const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
					if (!skeleton)
						continue;
					glm::mat4 meshLocal(1.0f);
					for (const ModelMesh& modelMesh : model->meshes)
					{
						if (modelMesh.Skeleton == skeletonId)
						{
							meshLocal = modelMesh.LocalTransform;
							break;
						}
					}
					const auto& jointWorlds = poseCache.JointWorldMatricesGet(scene, assets, entity, slot);
					const int jointCount = static_cast<int>((std::min)(skeleton->joints.size(), jointWorlds.size()));
					const glm::mat4 baseWorld = entityWorld * meshLocal;
					auto jointPosition = [&](int jointIndex) {
						return glm::vec3(baseWorld * jointWorlds[static_cast<std::size_t>(jointIndex)] *
							glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
					};
					std::vector<glm::vec4> jointColors(static_cast<std::size_t>(jointCount), jointColor);
					if (const auto* body = registry.TryGet<RigidBodyComponent>(entity))
					{
						for (const PhysicsSolver& solver : body->Solvers)
						{
							if (!solver.Enabled || solver.SkeletonSlot != slot)
								continue;
							std::vector<int> solverBones;
							PhysicsSolverBoneIndicesGet(*skeleton, solver, slot, solverBones);
							for (const int boneIndex : solverBones)
							{
								if (boneIndex >= 0 && boneIndex < jointCount)
								{
									jointColors[static_cast<std::size_t>(boneIndex)] =
										solver.Type == PhysicsSolverType::PhysicalAnimation ? springColor : railColor;
								}
							}
						}
					}
					for (int jointIndex = 0; jointIndex < jointCount; ++jointIndex)
					{
						const SkeletonJoint& joint = skeleton->joints[static_cast<std::size_t>(jointIndex)];
						const bool selected = selectionOnly &&
							entity == settings.SelectedEntity &&
							slot == settings.SelectedSkeletonSlot &&
							jointIndex == settings.SelectedBone;
						glm::vec4 color = joint.control ? controlColor : jointColors[static_cast<std::size_t>(jointIndex)];
						if (!settings.SolverBones)
							color = joint.control ? controlColor : jointColor;
						if (selected)
							color = selectedColor;
						const glm::vec3 position = jointPosition(jointIndex);
						if (joint.parent >= 0 && joint.parent < jointCount)
							appendWorld(jointPosition(joint.parent), position, color);
						emitCross(position, selected ? 0.045f : (joint.control ? 0.028f : 0.014f), color);
						if (joint.control && settings.ControlShapes && joint.controlShape != SkeletonControlShape::None)
						{
							const glm::mat4 controlWorld = baseWorld * jointWorlds[static_cast<std::size_t>(jointIndex)];
							const TransformDecomposition controlDecomp = TransformDecomposeGet(controlWorld);
							const glm::mat4 controlFrame = glm::translate(glm::mat4(1.0f), controlDecomp.Position) *
								glm::mat4_cast(controlDecomp.Rotation);
							const float shapeSize = (std::max)(0.01f, joint.controlSize);
							const glm::vec4 shapeColor = selected
								? glm::vec4(joint.controlColor, 1.0f)
								: glm::vec4(joint.controlColor * 0.85f, 1.0f);
							auto localEmit = [&](const glm::vec3& a, const glm::vec3& b) {
								appendWorld(glm::vec3(controlFrame * glm::vec4(a, 1.0f)),
									glm::vec3(controlFrame * glm::vec4(b, 1.0f)), shapeColor);
							};
							switch (joint.controlShape)
							{
							case SkeletonControlShape::Circle:
								EmitCircle(localEmit, shapeSize, 0, 0.0f, 20);
								EmitCircle(localEmit, shapeSize, 1, 0.0f, 20);
								EmitCircle(localEmit, shapeSize, 2, 0.0f, 20);
								break;
							case SkeletonControlShape::Square:
								EmitBox(localEmit, glm::vec3(shapeSize * 0.75f));
								break;
							case SkeletonControlShape::Diamond:
							{
								const glm::vec3 a(shapeSize, 0.0f, 0.0f);
								const glm::vec3 b(0.0f, shapeSize, 0.0f);
								const glm::vec3 c(0.0f, 0.0f, shapeSize);
								for (int axis = 0; axis < 3; ++axis)
								{
									const glm::vec3 p0 = axis == 0 ? b : a;
									const glm::vec3 p1 = axis == 2 ? b : c;
									localEmit(p0, p1);
									localEmit(p1, -p0);
									localEmit(-p0, -p1);
									localEmit(-p1, p0);
								}
								break;
							}
							case SkeletonControlShape::Cross:
								localEmit(glm::vec3(-shapeSize, 0.0f, 0.0f), glm::vec3(shapeSize, 0.0f, 0.0f));
								localEmit(glm::vec3(0.0f, -shapeSize, 0.0f), glm::vec3(0.0f, shapeSize, 0.0f));
								localEmit(glm::vec3(0.0f, 0.0f, -shapeSize), glm::vec3(0.0f, 0.0f, shapeSize));
								break;
							case SkeletonControlShape::None:
							default:
								break;
							}
						}
					}

					if (settings.IkLinks)
					{
						for (const SkeletonIkSolver& solver : skeleton->ikSolvers)
						{
							if (!solver.enabled || solver.endBone < 0 || solver.endBone >= jointCount ||
								solver.targetBone < 0 || solver.targetBone >= jointCount)
							{
								continue;
							}
							bool chainContainsSelected = solver.endBone == settings.SelectedBone ||
								solver.targetBone == settings.SelectedBone || solver.poleBone == settings.SelectedBone;
							std::vector<int> chain;
							const int chainLimit = solver.chainRootBone >= 0
								? jointCount : glm::clamp(solver.chainLength, 1, 8);
							int current = skeleton->joints[static_cast<std::size_t>(solver.endBone)].parent;
							int guard = 0;
							while (current >= 0 && current < jointCount &&
								static_cast<int>(chain.size()) < (std::max)(1, chainLimit) && guard++ <= jointCount)
							{
								chain.push_back(current);
								if (current == settings.SelectedBone)
									chainContainsSelected = true;
								if (current == solver.chainRootBone)
									break;
								current = skeleton->joints[static_cast<std::size_t>(current)].parent;
							}
							if (selectionOnly && settings.SelectedBone >= 0 && !chainContainsSelected)
								continue;
							const glm::vec3 endPosition = jointPosition(solver.endBone);
							const glm::vec3 targetPosition = jointPosition(solver.targetBone);
							appendWorld(endPosition, targetPosition, ikColor);
							emitCross(targetPosition, 0.024f, ikColor);
							for (const int jointIndex : chain)
							{
								if (jointIndex >= 0 && jointIndex < jointCount)
									emitCross(jointPosition(jointIndex), 0.018f, ikColor);
							}
							if (solver.poleBone >= 0 && solver.poleBone < jointCount)
							{
								const glm::vec3 polePosition = jointPosition(solver.poleBone);
								emitCross(polePosition, 0.024f, ikColor);
								if (!chain.empty())
									appendWorld(polePosition, jointPosition(chain.front()), ikColor);
							}
						}
					}

					if (settings.RigConstraints)
					{
						for (const SkeletonRigConstraint& constraint : skeleton->rigConstraints)
						{
							if (!constraint.enabled || constraint.targetBone < 0 || constraint.targetBone >= jointCount ||
								constraint.sourceBone < 0 || constraint.sourceBone >= jointCount)
							{
								continue;
							}
							if (selectionOnly && settings.SelectedBone >= 0 &&
								constraint.targetBone != settings.SelectedBone &&
								constraint.sourceBone != settings.SelectedBone)
							{
								continue;
							}
							appendWorld(jointPosition(constraint.sourceBone), jointPosition(constraint.targetBone),
								rigConstraintColor);
						}
					}

					if (settings.Sockets)
					{
						for (const SkeletonSocket& socket : skeleton->sockets)
						{
							if (socket.boneIndex < 0 || socket.boneIndex >= jointCount)
								continue;
							if (selectionOnly && settings.SelectedBone >= 0 && socket.boneIndex != settings.SelectedBone)
								continue;
							const glm::mat4 socketWorld = baseWorld *
								jointWorlds[static_cast<std::size_t>(socket.boneIndex)] * socket.localTransform;
							const glm::vec3 position(socketWorld[3]);
							emitCross(position, 0.03f, socketColor);
							appendWorld(position, position + glm::vec3(socketWorld * glm::vec4(0.0f, 0.08f, 0.0f, 0.0f)), socketColor);
							appendWorld(position, position + glm::vec3(socketWorld * glm::vec4(0.08f, 0.0f, 0.0f, 0.0f)), socketColor);
						}
					}
				}
			});
		}

		if (settings.CharacterControllers)
		{
			registry.EachEntity([&](EntityId entity) {
				if (selectionOnly && entity != settings.SelectedEntity)
					return;
				const auto* character = registry.TryGet<CharacterControllerComponent>(entity);
				if (!character || !character->Enabled)
					return;
				const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
				const float radius = (std::max)(0.02f, character->Radius);
				const float height = (std::max)(radius * 2.0f + 0.02f,
					character->Crouching ? character->CrouchHeight : character->Height);
				const float halfHeight = height * 0.5f;
				const float halfCylinder = (std::max)(0.01f, halfHeight - radius);
				const glm::mat4 capsuleFrame = entityWorld *
					glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, halfHeight + character->CenterOffset, 0.0f));
				const glm::vec4 capsuleColor = character->Grounded
					? glm::vec4{ 0.2f, 0.95f, 1.0f, 1.0f }
					: character->WallHit ? glm::vec4{ 1.0f, 0.55f, 0.2f, 1.0f }
					: glm::vec4{ 1.0f, 0.85f, 0.25f, 1.0f };
				auto appendCapsule = [&](const glm::vec3& a, const glm::vec3& b) {
					appendWorld(glm::vec3(capsuleFrame * glm::vec4(a, 1.0f)),
						glm::vec3(capsuleFrame * glm::vec4(b, 1.0f)), capsuleColor);
				};
				EmitCapsule(appendCapsule, radius, halfCylinder);
				const glm::vec3 feet(entityWorld[3]);
				emitCross(feet, 0.06f, capsuleColor);
				if (settings.CharacterDebug)
				{
					const glm::vec3 groundNormal = glm::length(character->GroundNormal) > 0.001f
						? glm::normalize(character->GroundNormal) : glm::vec3(0.0f, 1.0f, 0.0f);
					appendWorld(feet, feet + groundNormal * 0.45f, glm::vec4{ 0.3f, 1.0f, 0.45f, 1.0f });
					const glm::vec3 velocityOrigin = feet + glm::vec3(0.0f, 0.9f, 0.0f);
					const float speed = glm::length(character->Velocity);
					if (speed > 0.02f)
						appendWorld(velocityOrigin, velocityOrigin + character->Velocity * 0.18f,
							glm::vec4{ 1.0f, 0.35f, 0.3f, 1.0f });
					const auto* mesh = registry.TryGet<MeshComponent>(entity);
					const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
					if (model && character->SkeletonSlot >= 0 &&
						character->SkeletonSlot < static_cast<int>(model->skeletonIds.size()))
					{
						const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(character->SkeletonSlot)];
						const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
						if (skeleton)
						{
							glm::mat4 meshLocal(1.0f);
							for (const ModelMesh& modelMesh : model->meshes)
							{
								if (modelMesh.Skeleton == skeletonId)
								{
									meshLocal = modelMesh.LocalTransform;
									break;
								}
							}
							const auto& jointWorlds = poseCache.JointWorldMatricesGet(
								scene, assets, entity, character->SkeletonSlot);
							const auto drawFootRay = [&](const CharacterFootIkConfig& foot) {
								if (!foot.Enabled || foot.FootBone.empty())
									return;
								int boneIndex = -1;
								if (!SkeletonBoneIndexFind(*skeleton, foot.FootBone, boneIndex) ||
									boneIndex < 0 || boneIndex >= static_cast<int>(jointWorlds.size()))
									return;
								const glm::vec3 footWorld = glm::vec3(entityWorld * meshLocal *
									jointWorlds[static_cast<std::size_t>(boneIndex)] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
								const glm::vec3 rayEnd = footWorld - glm::vec3(0.0f, foot.RaycastDistance, 0.0f);
								appendWorld(footWorld, rayEnd, glm::vec4{ 1.0f, 0.72f, 0.2f, 1.0f });
								emitCross(footWorld, 0.035f, glm::vec4{ 1.0f, 0.72f, 0.2f, 1.0f });
							};
							for (const CharacterFootIkConfig& foot : character->FootIkEntries)
								drawFootRay(foot);
						}
					}
				}
			});
		}

		if (settings.Colliders)
		{
			registry.EachEntity([&](EntityId entity) {
				if (selectionOnly && entity != settings.SelectedEntity)
					return;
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
					if (selectionOnly &&
						(collider.Target != ColliderTarget::Bone ||
						 collider.SkeletonSlot != settings.SelectedSkeletonSlot ||
						 collider.BoneIndex != settings.SelectedBone))
						continue;
					// Solver-driven rigs suppress the entity compound body unless a
					// constraint explicitly references it; bone bodies are active.
					if (collider.Target == ColliderTarget::Entity &&
						PhysicsEntityBodySuppressed(scene, entity, *body))
					{
						continue;
					}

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
					case ColliderType::ConvexHull:
					{
						bool drewHull = false;
						if (collider.HullPoints.size() >= 4)
						{
							JPH::Array<JPH::Vec3> points;
							points.reserve(collider.HullPoints.size());
							for (const glm::vec3& point : collider.HullPoints)
								points.push_back(JPH::Vec3(point.x, point.y, point.z));
							JPH::ConvexHullShapeSettings settings(points, 0.02f);
							JPH::Shape::ShapeResult hullResult = settings.Create();
							if (hullResult.IsValid())
							{
								const JPH::ConvexHullShape* hull =
									static_cast<const JPH::ConvexHullShape*>(hullResult.Get().GetPtr());
								const JPH::Vec3 centerOfMass = hull->GetCenterOfMass();
								for (JPH::uint face = 0; face < hull->GetNumFaces(); ++face)
								{
									JPH::uint vertexIndices[64]{};
									const JPH::uint count = hull->GetFaceVertices(face, 64, vertexIndices);
									const JPH::uint usable = (std::min)(count, JPH::uint{ 64 });
									for (JPH::uint index = 0; index < usable; ++index)
									{
										const JPH::Vec3 a = hull->GetPoint(vertexIndices[index]) + centerOfMass;
										const JPH::Vec3 b = hull->GetPoint(vertexIndices[(index + 1) % usable]) + centerOfMass;
										appendLine(glm::vec3(a.GetX(), a.GetY(), a.GetZ()), glm::vec3(b.GetX(), b.GetY(), b.GetZ()));
									}
								}
								drewHull = true;
							}
						}
						if (!drewHull)
						{
							if (collider.HullPoints.size() >= 2)
							{
								glm::vec3 boundsMin = collider.HullPoints.front();
								glm::vec3 boundsMax = collider.HullPoints.front();
								for (const glm::vec3& point : collider.HullPoints)
								{
									boundsMin = glm::min(boundsMin, point);
									boundsMax = glm::max(boundsMax, point);
								}
								const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
								const glm::vec3 halfExtent = glm::max((boundsMax - boundsMin) * 0.5f, glm::vec3(0.005f));
								const auto boxLine = [&](const glm::vec3& a, const glm::vec3& b) {
									appendLine(center + a, center + b);
								};
								EmitBox(boxLine, halfExtent);
							}
							else
							{
								const glm::vec3 halfExtent = glm::max(collider.ShapeSize * 0.5f, glm::vec3(0.005f));
								EmitBox(appendLine, halfExtent);
							}
						}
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
		if (selectionOnly && hasSelection && !settings.Bones)
		{
			const auto* meshComponent = registry.TryGet<MeshComponent>(settings.SelectedEntity);
			const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
			if (model && settings.SelectedSkeletonSlot >= 0 &&
				settings.SelectedSkeletonSlot < static_cast<int>(model->skeletonIds.size()))
			{
				const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(settings.SelectedSkeletonSlot)];
				const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
				if (skeleton && settings.SelectedBone < static_cast<int>(skeleton->joints.size()))
				{
					glm::mat4 meshLocal(1.0f);
					for (const ModelMesh& modelMesh : model->meshes)
					{
						if (modelMesh.Skeleton == skeletonId)
						{
							meshLocal = modelMesh.LocalTransform;
							break;
						}
					}
					const auto& jointWorlds = poseCache.JointWorldMatricesGet(
						scene, assets, settings.SelectedEntity, settings.SelectedSkeletonSlot);
					if (settings.SelectedBone < static_cast<int>(jointWorlds.size()))
					{
						const glm::mat4 entityWorld = EntityWorldTransformGet(scene, settings.SelectedEntity);
						auto jointPosition = [&](int jointIndex) {
							return glm::vec3(entityWorld * meshLocal * jointWorlds[static_cast<std::size_t>(jointIndex)] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
						};
						const glm::vec3 selectedPosition = jointPosition(settings.SelectedBone);
						const glm::vec4 boneColor{ 1.0f, 0.86f, 0.25f, 1.0f };
						const int parent = skeleton->joints[static_cast<std::size_t>(settings.SelectedBone)].parent;
						if (parent >= 0 && parent < static_cast<int>(jointWorlds.size()))
							appendWorld(jointPosition(parent), selectedPosition, boneColor);
						emitCross(selectedPosition, 0.05f, boneColor);
					}
				}
			}
		}

		if (!settings.Constraints)
			return;

		// Draw physics constraints: anchor markers, connecting line and the
		// hinge/slider axis. Bone endpoints resolve from the evaluated skeleton
		// pose, so anchors follow animated and solver-driven bones directly.
		registry.EachEntity([&](EntityId entity) {
			if (selectionOnly && entity != settings.SelectedEntity)
				return;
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

				if (selectionOnly &&
					!referencesSelectedBone(constraint.BodyA) &&
					!referencesSelectedBone(constraint.BodyB))
				{
					continue;
				}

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
