#pragma once
#include "Assets/AssetTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace Rune
{
	struct AnimationComponent;
	enum class AnimationEventPayloadType : std::uint8_t;
	struct ModelAsset;
	class AssetRegistry;
	class Scene;
	struct SkeletonSocket;

	// Sample a single animation channel at a clip time in seconds.
	glm::vec4 SampleAnimationChannel(const AnimationChannel& channel, float time);

	// Evaluates a skeleton at a clip time and returns skinning matrices
	// (world joint transform * inverse bind transform) ready for GPU upload.
	std::vector<glm::mat4> EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides = nullptr);

	// Evaluates a skeleton at a clip time and returns joint world transforms in
	// skeleton/model space (without inverse bind transforms).
	std::vector<glm::mat4> EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides = nullptr);

	// Reusable-output variant that evaluates the full animation component
	// (direct clip, state machine crossfade/blend, additive layers, control input
	// bindings, rig constraints, IK and runtime solver/IK overrides).
	void EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationComponent* animation,
		const ModelAsset* model,
		const AssetRegistry& assets,
		std::vector<glm::mat4>& outWorldMatrices,
		bool applyPhysicsOverrides = true);

	void EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationComponent* animation,
		const ModelAsset* model,
		const AssetRegistry& assets,
		std::vector<glm::mat4>& outSkinMatrices);

	// Reusable-output variants avoid allocating palette vectors every frame.
	void EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outWorldMatrices);

	void EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outSkinMatrices);

	// Advances playback, state-machine transitions/crossfades, animation events
	// and root motion for one entity. Also updates attached socket entities.
	void AnimationComponentAdvance(Scene& scene, const AssetRegistry& assets, float deltaTime);
	bool AnimationParameterSet(AnimationComponent& animation, const std::string& name, float value);
	bool AnimationStateRequest(AnimationComponent& animation, const std::string& state, float duration = -1.0f);
	bool AnimationTriggerFire(AnimationComponent& animation, const std::string& name);
	bool AnimationEventConsume(AnimationComponent& animation, std::string& eventName);
	bool AnimationEventConsumeData(AnimationComponent& animation, std::string& eventName,
		std::string& payload);
	// Consumes the next prioritized dispatched event record (priority descending,
	// then stable emission order). Marks the matching trace entry consumed.
	bool AnimationEventConsumeRecord(AnimationComponent& animation, struct AnimationEventRecord& out);
	// Emits a graph-level/manual event by definition name (or an ad-hoc event when
	// no definition exists). An empty payload uses the definition default.
	bool AnimationEventEmit(AnimationComponent& animation, const std::string& eventName,
		const std::string& payload = std::string());
	// Validates typed payload syntax and the event graph's references/conditions.
	bool AnimationEventPayloadValidate(AnimationEventPayloadType type, const std::string& payload,
		std::string* outIssue = nullptr);
	bool AnimationEventGraphValidate(const AnimationComponent& animation,
		std::vector<std::string>& outIssues);

	// Named socket world transform in skeleton/model space (bone world * socket local).
	bool SkeletonSocketWorldMatrixGet(const SkeletonAsset& skeleton,
		const std::vector<glm::mat4>& jointWorlds,
		const std::string& socketName,
		glm::mat4& outWorld);
	bool SkeletonBoneIndexFind(const SkeletonAsset& skeleton, const std::string& name, int& outIndex);

	struct AnimationRetargetOptions
	{
		float SampleRate = 30.0f;
		bool RetargetRootTranslation = true;
		// <= 0 derives the source-to-target scale from the hips bind height ratio.
		float RootTranslationScale = 0.0f;
	};

	struct AnimationRetargetResult
	{
		int MappedRoles = 0;
		int TargetBoneCount = 0;
		int SourceBoneCount = 0;
		std::string MissingRoles;
	};

	// Retargets a clip from sourceSkeleton to targetSkeleton using both
	// skeletons' assigned humanoid role maps. World-space rotation deltas from
	// the source bind pose are applied to the target bind pose, and hips/root
	// translation is scaled to the target proportions. Produces a sampled
	// AnimationAsset whose channels target targetSkeleton's node indices.
	bool AnimationRetargetHumanoid(const SkeletonAsset& sourceSkeleton,
		const SkeletonAsset& targetSkeleton, const AnimationAsset& sourceClip,
		AnimationAsset& outClip, const AnimationRetargetOptions& options = {},
		AnimationRetargetResult* outResult = nullptr);
}
