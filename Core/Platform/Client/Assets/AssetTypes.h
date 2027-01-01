#pragma once
#include <vulkan/vulkan.h>
#include "vk_mem_alloc.h"
#include "glm/glm.hpp"
#include <cstdint>
#include <array>
#include <string>
#include <vector>
namespace Rune {

	// ─── Handle ───────────────────────────────────────────────────────────────
	static constexpr uint32_t INVALID_ASSET_ID = UINT32_MAX;
	using AssetId = uint32_t;

	struct AssetHandle
	{
		AssetId index = INVALID_ASSET_ID;
		bool IsValid() const { return index != INVALID_ASSET_ID; }
		bool operator==(const AssetHandle&) const = default;
	};

	// ─── Geometry ─────────────────────────────────────────────────────────────
	struct Vertex
	{
		glm::vec3 position;
		glm::vec3 normal;
		glm::vec4 tangent;   // w = bitangent sign
		glm::vec2 texCoord;
		glm::uvec4 joints{ 0u };
		glm::vec4 weights{ 0.0f };
		glm::vec2 texCoord1{ 0.0f };
	};

	// ─── Sub-primitive (one draw call worth of indices + material) ─────────────
	struct MeshPrimitive
	{
		uint32_t  firstIndex{ 0 };
		uint32_t  indexCount{ 0 };
		AssetId   materialId{ INVALID_ASSET_ID };
		glm::vec3 boundsMin{ 0.0f };
		glm::vec3 boundsMax{ 0.0f };
		bool      hasBounds{ false };
	};

	// ─── Skeleton / bind pose ─────────────────────────────────────────────────
	enum class SkeletonControlChannel : std::uint8_t
	{
		PositionX,
		PositionY,
		PositionZ,
		RotationX,
		RotationY,
		RotationZ,
		ScaleUniform,
	};

	enum class SkeletonControlShape : std::uint8_t
	{
		None,
		Circle,
		Square,
		Diamond,
		Cross,
	};

	enum class SkeletonControlBindingTarget : std::uint8_t
	{
		BoneChannel,
		AnimParameter,
		IkWeight,
	};

	// Optional direct input binding on a control bone. The action value is
	// applied to the control's local bind transform after animation sampling,
	// or drives an animation parameter / IK solver weight.
	struct SkeletonControlBinding
	{
		std::string inputAction;
		SkeletonControlChannel channel = SkeletonControlChannel::PositionX;
		float scale = 1.0f;
		bool enabled = true;
		SkeletonControlBindingTarget target = SkeletonControlBindingTarget::BoneChannel;
		std::string targetName; // Parameter name or IK solver name for non-bone targets.
	};

	struct SkeletonJoint
	{
		std::string name;
		std::int32_t parent = -1;
		std::uint32_t nodeIndex = 0;
		glm::mat4 localBind{ 1.0f };
		// Model-space transform of non-joint ancestor nodes for skeleton roots.
		glm::mat4 rootBind{ 1.0f };
		// Editor reparent correction applied after animation sampling and before
		// per-entity bone overrides, preserving the bone's world transform.
		glm::mat4 localOffset{ 1.0f };
		// Set when the editor edits this joint's parent/offset so project saves
		// can persist and restore only modified bones.
		bool reparented = false;
		// Editor-created bones were appended after import and may be deleted.
		bool added = false;
		// Editor-edited joint name, persisted on project save.
		bool renamed = false;
		// Control bones drive IK/constraints and do not skin vertices.
		bool control = false;
		// Editor-authored local bind transform for an imported control bone.
		bool bindEdited = false;
		SkeletonControlShape controlShape = SkeletonControlShape::Circle;
		glm::vec3 controlColor{ 0.2f, 0.9f, 1.0f };
		float controlSize = 0.08f;
		std::vector<SkeletonControlBinding> controlBindings;
		glm::mat4 inverseBind{ 1.0f };
	};

	enum class SkeletonIkType : std::uint8_t
	{
		TwoBone,
		Ccd,
		Fabrik,
		Aim,
	};

	// Editor-authored inverse kinematics solver. chainRootBone (or chainLength
	// when unset) defines the explicit parent chain below endBone that rotates
	// to bring endBone to targetBone. Optional poleBone/vector controls bend
	// direction. Aim rotates the end bone toward the target instead of reaching it.
	struct SkeletonIkSolver
	{
		std::string name = "IK Solver";
		SkeletonIkType type = SkeletonIkType::Ccd;
		int endBone = -1;
		int targetBone = -1;
		int chainRootBone = -1;
		int chainLength = 2;
		int iterations = 16;
		int poleBone = -1;
		glm::vec3 poleVector{ 0.0f };
		float weight = 1.0f;
		float maxAngleDegrees = 180.0f;
		bool stretch = false;
		bool enabled = true;
		// Optional input action: when non-empty, its value blends the solver
		// between FK (0) and IK (1), enabling an IK/FK switch without scripts.
		std::string switchAction;
	};

	enum class SkeletonRigConstraintType : std::uint8_t
	{
		CopyTransform,
		Aim,
		Parent,
	};

	// Animation-space constraint evaluated before physics/IK. sourceBone drives
	// targetBone; offset is applied in source space. CopyTransform copies only
	// the enabled channels; Parent copies all channels; Aim rotates the target's
	// +Y axis toward the source.
	struct SkeletonRigConstraint
	{
		std::string name = "Rig Constraint";
		SkeletonRigConstraintType type = SkeletonRigConstraintType::CopyTransform;
		int targetBone = -1;
		int sourceBone = -1;
		bool copyPosition = true;
		bool copyRotation = true;
		bool copyScale = true;
		float weight = 1.0f;
		glm::mat4 offset{ 1.0f };
		bool enabled = true;
	};

	struct SkeletonSocket
	{
		std::string name = "Socket";
		int boneIndex = -1;
		glm::mat4 localTransform{ 1.0f };
	};

	// Humanoid role map used by character setup, auto foot IK and presets.
	// Indices refer to SkeletonAsset::joints; -1 means unassigned.
	struct SkeletonHumanoidProfile
	{
		int hips = -1;
		int spine = -1;
		int chest = -1;
		int neck = -1;
		int head = -1;
		int leftShoulder = -1;
		int leftUpperArm = -1;
		int leftLowerArm = -1;
		int leftHand = -1;
		int rightShoulder = -1;
		int rightUpperArm = -1;
		int rightLowerArm = -1;
		int rightHand = -1;
		int leftUpperLeg = -1;
		int leftLowerLeg = -1;
		int leftFoot = -1;
		int rightUpperLeg = -1;
		int rightLowerLeg = -1;
		int rightFoot = -1;
		bool assigned = false;
	};

	struct SkeletonAsset
	{
		std::string name;
		std::vector<SkeletonJoint> joints;
		std::vector<SkeletonIkSolver> ikSolvers;
		std::vector<SkeletonRigConstraint> rigConstraints;
		std::vector<SkeletonSocket> sockets;
		SkeletonHumanoidProfile humanoid;
		// Parent-before-child order computed once at load to avoid allocation and
		// recursive traversal during per-frame pose and bone-collider evaluation.
		std::vector<std::int32_t> evaluationOrder;
	};
	

	// Per-entity runtime local joint overrides applied after animation sampling.
	// Physics solver simulation writes these each step without mutating shared assets.
	struct BoneTransformOverride
	{
		std::uint32_t jointIndex = 0;
		glm::mat4 localTransform{ 1.0f };
		bool enabled = true;
		bool physicsDriven = false;
	};

	enum class AnimationPath : std::uint8_t
	{
		Translation,
		Rotation,
		Scale,
	};

	enum class AnimationInterpolation : std::uint8_t
	{
		Step,
		Linear,
		CubicSpline,
	};

	struct AnimationKeyframe
	{
		float time = 0.0f;
		glm::vec4 value{ 0.0f }; // Translation/Scale use xyz; Rotation uses xyzw.
		glm::vec4 inTangent{ 0.0f };
		glm::vec4 outTangent{ 0.0f };
	};

	struct AnimationChannel
	{
		std::uint32_t nodeIndex = 0;
		AnimationPath path = AnimationPath::Translation;
		AnimationInterpolation interpolation = AnimationInterpolation::Linear;
		std::vector<AnimationKeyframe> keyframes;
	};

	struct AnimationAsset
	{
		std::string name;
		float duration = 0.0f;
		std::vector<AnimationChannel> channels;
		// True for animations generated by the editor (e.g. humanoid retargeting)
		// so project save/load persists the generated channels, not only imported GLB clips.
		bool generated = false;
	};

	// ─── GPU mesh (owns VkBuffers) ─────────────────────────────────────────────
	// CPU-side vertex subset retained for physics hull generation. Positions are
	// in model space for skinned meshes and mesh-local space otherwise.
	struct CollisionVertex
	{
		glm::vec3 position{ 0.0f };
		glm::uvec4 joints{ 0u };
		glm::vec4 weights{ 0.0f };
	};

	struct MeshAsset
	{
		std::string   name;
		VkBuffer      vertexBuffer = VK_NULL_HANDLE;
		VkBuffer      indexBuffer = VK_NULL_HANDLE;
		VmaAllocation vertexAlloc = VK_NULL_HANDLE;
		VmaAllocation indexAlloc = VK_NULL_HANDLE;
		uint32_t      vertexCount = 0;
		uint32_t      indexCount = 0;
		std::vector<CollisionVertex> collisionVertices;
		AssetId       primarySkeletonId = INVALID_ASSET_ID;
		AssetId       primaryAnimationId = INVALID_ASSET_ID;
		glm::vec3     boundsMin{ 0.0f };
		glm::vec3     boundsMax{ 0.0f };
		bool          hasBounds = false;

		std::vector<MeshPrimitive> primitives;
		std::vector<AssetId> skeletonIds;
		std::vector<AssetId> animationIds;
	};

	// One mesh instance inside a loaded model. A model may reference the same
	// MeshAsset multiple times through different glTF nodes/transforms.
	struct ModelMesh
	{
		AssetId     Mesh = INVALID_ASSET_ID;
		AssetId     Skeleton = INVALID_ASSET_ID;
		std::string Name;
		glm::mat4   LocalTransform{ 1.0f };
	};

	// A model asset is the shared grouping of meshes, materials, skeletons and
	// animation clips loaded from one file. Entities instance this asset.
	struct ModelAsset
	{
		std::string name;
		std::vector<ModelMesh> meshes;
		std::vector<AssetId> materialIds;
		std::vector<AssetId> skeletonIds;
		std::vector<AssetId> animationIds;
		AssetId primarySkeletonId = INVALID_ASSET_ID;
		AssetId primaryAnimationId = INVALID_ASSET_ID;
		glm::vec3 boundsMin{ 0.0f };
		glm::vec3 boundsMax{ 0.0f };
		bool hasBounds = false;
	};

	// ─── GPU texture ──────────────────────────────────────────────────────────
	struct TextureAsset
	{
		VkImage       image = VK_NULL_HANDLE;
		VkImageView   view = VK_NULL_HANDLE;
		VkSampler     sampler = VK_NULL_HANDLE;
		VmaAllocation alloc = VK_NULL_HANDLE;
		VkFormat      format = VK_FORMAT_UNDEFINED;
		uint32_t      width = 0;
		uint32_t      height = 0;
	};

	// ─── PBR material (holds handles into TextureAsset pool) ──────────────────
	enum class MaterialAlphaMode : std::uint8_t
	{
		Opaque = 0,
		Mask = 1,
		Blend = 2,
	};

	// Texture inputs in descriptor binding order. Each slot maps to one material
	// descriptor binding and one bit in MaterialUniforms::TextureFlags.
	enum class MaterialTextureSlot : std::uint8_t
	{
		BaseColor = 0,
		MetallicRoughness,
		Normal,
		Emissive,
		Occlusion,
		Specular,
		SpecularColor,
		Clearcoat,
		ClearcoatRoughness,
		ClearcoatNormal,
		SheenColor,
		SheenRoughness,
		Anisotropy,
		Transmission,
		Thickness,
		DiffuseTransmission,
		DiffuseTransmissionColor,
		Iridescence,
		IridescenceThickness,
		Count
	};
	constexpr std::size_t MaterialTextureCount = static_cast<std::size_t>(MaterialTextureSlot::Count);
	constexpr std::size_t MaterialTextureIndex(MaterialTextureSlot slot) { return static_cast<std::size_t>(slot); }

	// Material descriptor set layout: slots 0..2 use bindings 0..2, binding 3 is the
	// MaterialUniforms UBO, and slots 3..18 use bindings 4..19.
	inline constexpr std::uint32_t MaterialTextureBindingGet(MaterialTextureSlot slot)
	{
		const std::uint32_t index = static_cast<std::uint32_t>(slot);
		return index < 3u ? index : index + 1u;
	}
	inline constexpr std::uint32_t MaterialBindingCount = 1u + static_cast<std::uint32_t>(MaterialTextureCount);

	inline std::array<AssetId, MaterialTextureCount> InvalidMaterialTextureIds()
	{
		std::array<AssetId, MaterialTextureCount> ids{};
		ids.fill(INVALID_ASSET_ID);
		return ids;
	}

	// KHR_texture_transform parameters plus the TEXCOORD set (0 or 1) a slot samples.
	struct MaterialUvTransform
	{
		glm::vec2 Offset{ 0.0f };
		glm::vec2 Scale{ 1.0f };
		float Rotation = 0.0f;
		std::uint8_t TexCoord = 0;
	};

	struct MaterialAsset
	{
		std::string name;
		glm::vec4 baseColorFactor{ 1.0f };
		float     metallicFactor{ 1.0f };
		float     roughnessFactor{ 1.0f };
		float     alphaCutoff{ 0.5f };
		MaterialAlphaMode alphaMode{ MaterialAlphaMode::Opaque };
		bool      doubleSided{ false };

		std::array<AssetId, MaterialTextureCount> TextureIds = InvalidMaterialTextureIds();
		std::array<MaterialUvTransform, MaterialTextureCount> TextureTransforms{};

		glm::vec3 emissiveFactor{ 0.0f };          // glTF core emissive, scaled by emissiveStrength
		float     emissiveStrength{ 1.0f };        // KHR_materials_emissive_strength
		float     normalScale{ 1.0f };             // normalTexture.scale
		float     occlusionStrength{ 1.0f };       // occlusionTexture.strength
		bool      unlit{ false };                  // KHR_materials_unlit

		// Disney-style principled BSDF parameters (glTF KHR_materials_* factors).
		glm::vec3 specularColorFactor{ 1.0f };
		float     specularFactor{ 1.0f };          // KHR_materials_specular; dielectric F0 = 0.08 * factor
		float     anisotropyFactor{ 0.0f };        // KHR_materials_anisotropy strength
		float     anisotropyRotation{ 0.0f };      // radians
		glm::vec3 sheenColorFactor{ 0.0f };        // KHR_materials_sheen
		float     sheenRoughnessFactor{ 0.0f };
		float     clearcoatFactor{ 0.0f };         // KHR_materials_clearcoat
		float     clearcoatRoughnessFactor{ 0.0f };
		float     subsurfaceFactor{ 0.0f };        // KHR_materials_diffuse_transmission factor
		glm::vec3 diffuseTransmissionColorFactor{ 1.0f };
		float     transmissionFactor{ 0.0f };      // KHR_materials_transmission
		float     ior{ 1.5f };                     // KHR_materials_ior
		float     thicknessFactor{ 0.0f };         // KHR_materials_volume
		glm::vec3 attenuationColor{ 1.0f };
		float     attenuationDistance{ 0.0f };     // 0 = no volume attenuation (infinite distance)
		float     iridescenceFactor{ 0.0f };       // KHR_materials_iridescence
		float     iridescenceIor{ 1.3f };
		float     iridescenceThicknessMin{ 100.0f }; // nanometres
		float     iridescenceThicknessMax{ 400.0f };
		float     dispersion{ 0.0f };              // KHR_materials_dispersion (20 / Abbe number)
	};
}