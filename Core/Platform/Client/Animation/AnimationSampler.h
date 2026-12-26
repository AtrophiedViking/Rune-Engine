#pragma once
#include "Assets/AssetTypes.h"
#include <glm/glm.hpp>
#include <vector>

namespace Rune
{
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
}
