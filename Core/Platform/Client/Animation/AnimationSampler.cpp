#include "AnimationSampler.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace Rune
{
	namespace
	{
		glm::quat QuatFromVec4(const glm::vec4& value)
		{
			return glm::quat(value.w, value.x, value.y, value.z);
		}

		glm::vec4 Vec4FromQuat(const glm::quat& value)
		{
			return { value.x, value.y, value.z, value.w };
		}

		glm::vec4 SampleChannel(const AnimationChannel& channel, float time)
		{
			const auto& keys = channel.keyframes;
			if (keys.empty())
				return glm::vec4(0.0f);
			if (keys.size() == 1 || time <= keys.front().time)
				return keys.front().value;
			if (time >= keys.back().time)
				return keys.back().value;

			const auto next = std::upper_bound(keys.begin(), keys.end(), time,
				[](float value, const AnimationKeyframe& key) { return value < key.time; });
			const AnimationKeyframe& b = *next;
			const AnimationKeyframe& a = *(next - 1);
			if (channel.interpolation == AnimationInterpolation::Step)
				return a.value;

			const float delta = b.time - a.time;
			const float t = delta > 0.000001f ? (time - a.time) / delta : 0.0f;

			if (channel.interpolation == AnimationInterpolation::CubicSpline)
			{
				const float t2 = t * t;
				const float t3 = t2 * t;
				const glm::vec4 value =
					(2.0f * t3 - 3.0f * t2 + 1.0f) * a.value +
					(t3 - 2.0f * t2 + t) * delta * a.outTangent +
					(-2.0f * t3 + 3.0f * t2) * b.value +
					(t3 - t2) * delta * b.inTangent;
				if (channel.path == AnimationPath::Rotation)
					return Vec4FromQuat(glm::normalize(QuatFromVec4(value)));
				return value;
			}

			if (channel.path == AnimationPath::Rotation)
			{
				const glm::quat rotation = glm::slerp(QuatFromVec4(a.value), QuatFromVec4(b.value), t);
				return Vec4FromQuat(rotation);
			}
			return glm::mix(a.value, b.value, t);
		}

		void DecomposeOrDefault(const glm::mat4& matrix,
			glm::vec3& translation, glm::quat& rotation, glm::vec3& scale)
		{
			translation = glm::vec3(matrix[3]);
			const glm::vec3 column0(matrix[0]);
			const glm::vec3 column1(matrix[1]);
			const glm::vec3 column2(matrix[2]);
			scale = {
				glm::length(column0),
				glm::length(column1),
				glm::length(column2)
			};
			if (glm::determinant(glm::mat3(matrix)) < 0.0f)
				scale.x = -scale.x;

			const glm::vec3 inverseScale{
				std::abs(scale.x) > 0.000001f ? 1.0f / scale.x : 0.0f,
				std::abs(scale.y) > 0.000001f ? 1.0f / scale.y : 0.0f,
				std::abs(scale.z) > 0.000001f ? 1.0f / scale.z : 0.0f
			};
			const glm::mat3 rotationMatrix(
				column0 * inverseScale.x,
				column1 * inverseScale.y,
				column2 * inverseScale.z);
			rotation = glm::quat_cast(rotationMatrix);
			const float rotationLength = glm::length(rotation);
			if (!std::isfinite(rotationLength) || rotationLength < 0.000001f)
				rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			else
				rotation = glm::normalize(rotation);
		}

		void BuildEvaluationOrder(const SkeletonAsset& skeleton, std::vector<std::int32_t>& order)
		{
			const std::size_t jointCount = skeleton.joints.size();
			if (skeleton.evaluationOrder.size() == jointCount)
			{
				order = skeleton.evaluationOrder;
				return;
			}

			order.clear();
			order.reserve(jointCount);
			std::vector<std::uint8_t> emitted(jointCount, 0);
			while (order.size() < jointCount)
			{
				bool progressed = false;
				for (std::size_t jointIndex = 0; jointIndex < jointCount; ++jointIndex)
				{
					if (emitted[jointIndex])
						continue;
					const std::int32_t parent = skeleton.joints[jointIndex].parent;
					if (parent >= 0 && static_cast<std::size_t>(parent) < jointCount && !emitted[static_cast<std::size_t>(parent)])
						continue;
					emitted[jointIndex] = 1;
					order.push_back(static_cast<std::int32_t>(jointIndex));
					progressed = true;
				}
				if (!progressed)
				{
					for (std::size_t jointIndex = 0; jointIndex < jointCount; ++jointIndex)
					{
						if (!emitted[jointIndex])
						{
							emitted[jointIndex] = 1;
							order.push_back(static_cast<std::int32_t>(jointIndex));
						}
					}
				}
			}
		}

		void EvaluateJointWorlds(
			const SkeletonAsset& skeleton,
			const AnimationAsset* animation,
			float time,
			const std::vector<BoneTransformOverride>* boneOverrides,
			std::vector<glm::mat4>& outWorldMatrices)
		{
			const std::size_t jointCount = skeleton.joints.size();
			outWorldMatrices.resize(jointCount);
			if (jointCount == 0)
				return;

			// Scratch buffers are reused across frames and call sites. The sampler is
			// evaluated on the main thread before rendering and physics stepping.
			thread_local std::vector<glm::vec3> translations;
			thread_local std::vector<glm::quat> rotations;
			thread_local std::vector<glm::vec3> scales;
			thread_local std::vector<glm::mat4> localMatrices;
			thread_local std::vector<std::int32_t> order;

			translations.resize(jointCount);
			rotations.resize(jointCount);
			scales.resize(jointCount);
			localMatrices.resize(jointCount);

			for (std::size_t i = 0; i < jointCount; ++i)
				DecomposeOrDefault(skeleton.joints[i].localBind, translations[i], rotations[i], scales[i]);

			if (animation && !animation->channels.empty())
			{
				for (const AnimationChannel& channel : animation->channels)
				{
					if (channel.keyframes.empty())
						continue;
					std::size_t jointIndex = jointCount;
					for (std::size_t i = 0; i < jointCount; ++i)
					{
						if (skeleton.joints[i].nodeIndex == channel.nodeIndex)
						{
							jointIndex = i;
							break;
						}
					}
					if (jointIndex >= jointCount)
						continue;

					const glm::vec4 value = SampleChannel(channel, time);
					switch (channel.path)
					{
					case AnimationPath::Translation:
						translations[jointIndex] = { value.x, value.y, value.z };
						break;
					case AnimationPath::Rotation:
					{
						glm::quat rotation = QuatFromVec4(value);
						const float length = glm::length(rotation);
						rotations[jointIndex] = length > 0.000001f ? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
						break;
					}
					case AnimationPath::Scale:
						scales[jointIndex] = { value.x, value.y, value.z };
						break;
					}
				}
			}

			for (std::size_t i = 0; i < jointCount; ++i)
			{
				localMatrices[i] = glm::translate(glm::mat4(1.0f), translations[i])
					* glm::mat4_cast(rotations[i])
					* glm::scale(glm::mat4(1.0f), scales[i]);
				if (skeleton.joints[i].parent < 0)
					localMatrices[i] = skeleton.joints[i].rootBind * localMatrices[i];
				localMatrices[i] = skeleton.joints[i].localOffset * localMatrices[i];
			}
			if (boneOverrides)
			{
				for (const BoneTransformOverride& boneOverride : *boneOverrides)
				{
					if (boneOverride.enabled && boneOverride.jointIndex < jointCount)
						localMatrices[boneOverride.jointIndex] = boneOverride.localTransform;
				}
			}

			BuildEvaluationOrder(skeleton, order);
			for (const std::int32_t jointIndex : order)
			{
				if (jointIndex < 0 || static_cast<std::size_t>(jointIndex) >= jointCount)
					continue;
				const std::int32_t parent = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
				if (parent >= 0 && static_cast<std::size_t>(parent) < jointCount)
					outWorldMatrices[static_cast<std::size_t>(jointIndex)] =
						outWorldMatrices[static_cast<std::size_t>(parent)] * localMatrices[static_cast<std::size_t>(jointIndex)];
				else
					outWorldMatrices[static_cast<std::size_t>(jointIndex)] = localMatrices[static_cast<std::size_t>(jointIndex)];
			}
		}
	}

	glm::vec4 SampleAnimationChannel(const AnimationChannel& channel, float time)
	{
		return SampleChannel(channel, time);
	}

	void EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outWorldMatrices)
	{
		EvaluateJointWorlds(skeleton, animation, time, boneOverrides, outWorldMatrices);
	}

	std::vector<glm::mat4> EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides)
	{
		std::vector<glm::mat4> worldMatrices;
		EvaluateSkeletonJointWorldMatrices(skeleton, animation, time, boneOverrides, worldMatrices);
		return worldMatrices;
	}

	void EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outSkinMatrices)
	{
		thread_local std::vector<glm::mat4> jointWorlds;
		EvaluateJointWorlds(skeleton, animation, time, boneOverrides, jointWorlds);
		outSkinMatrices.resize(jointWorlds.size());
		for (std::size_t i = 0; i < jointWorlds.size() && i < skeleton.joints.size(); ++i)
			outSkinMatrices[i] = jointWorlds[i] * skeleton.joints[i].inverseBind;
	}

	std::vector<glm::mat4> EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides)
	{
		std::vector<glm::mat4> skinMatrices;
		EvaluateSkeletonSkinMatrices(skeleton, animation, time, boneOverrides, skinMatrices);
		return skinMatrices;
	}
}
