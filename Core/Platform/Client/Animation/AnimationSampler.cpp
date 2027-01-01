#include "AnimationSampler.h"
#include "Assets/AssetRegistry.h"
#include "Input/InputSystem.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "ECS/TransformUtils.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <numeric>
#include <set>
#include <sstream>
#include <string>

namespace Rune
{
	namespace
	{
		struct PoseSample
		{
			std::vector<glm::vec3> translations;
			std::vector<glm::quat> rotations;
			std::vector<glm::vec3> scales;
		};

		struct PoseLayerInput
		{
			const AnimationAsset* Clip = nullptr;
			float Time = 0.0f;
			float Weight = 1.0f;
			bool Additive = false;
			int MaskRootBone = -1;
			int MaskDepth = -1;
			const std::vector<std::uint8_t>* BoneMask = nullptr;
		};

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

		glm::quat MatrixRotationGet(const glm::mat4& matrix)
		{
			glm::vec3 x(matrix[0]);
			glm::vec3 y(matrix[1]);
			glm::vec3 z(matrix[2]);
			const float xLength = glm::length(x);
			const float yLength = glm::length(y);
			const float zLength = glm::length(z);
			if (xLength > 0.000001f)
				x /= xLength;
			if (yLength > 0.000001f)
				y /= yLength;
			if (zLength > 0.000001f)
				z /= zLength;
			glm::quat rotation = glm::quat_cast(glm::mat3(x, y, z));
			const float rotationLength = glm::length(rotation);
			return rotationLength > 0.000001f
				? rotation / rotationLength
				: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		glm::quat RotationBetweenDirectionsGet(const glm::vec3& from, const glm::vec3& to)
		{
			const float fromLength = glm::length(from);
			const float toLength = glm::length(to);
			if (fromLength < 0.000001f || toLength < 0.000001f)
				return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			const glm::vec3 a = from / fromLength;
			const glm::vec3 b = to / toLength;
			const float dot = glm::clamp(glm::dot(a, b), -1.0f, 1.0f);
			if (dot > 0.999999f)
				return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			if (dot < -0.999999f)
			{
				glm::vec3 axis = glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f));
				if (glm::dot(axis, axis) < 0.000001f)
					axis = glm::cross(a, glm::vec3(1.0f, 0.0f, 0.0f));
				axis = glm::normalize(axis);
				return glm::quat(0.0f, axis.x, axis.y, axis.z);
			}
			const glm::vec3 axis = glm::cross(a, b);
			return glm::normalize(glm::quat(1.0f + dot, axis.x, axis.y, axis.z));
		}

		glm::quat ClampRotationAngle(const glm::quat& rotation, float maxDegrees)
		{
			if (maxDegrees >= 179.9f)
				return rotation;
			const float angle = glm::angle(rotation);
			if (angle <= 0.000001f)
				return rotation;
			const float clamped = (std::min)(angle, glm::radians(glm::clamp(maxDegrees, 0.0f, 180.0f)));
			const glm::vec3 axis = glm::axis(rotation);
			return glm::angleAxis(clamped, axis);
		}

		bool JointIsDescendantOf(const SkeletonAsset& skeleton, int ancestor, int joint)
		{
			const int jointCount = static_cast<int>(skeleton.joints.size());
			int current = joint;
			int guard = 0;
			while (current >= 0 && current < jointCount && guard++ <= jointCount)
			{
				if (current == ancestor)
					return true;
				current = skeleton.joints[static_cast<std::size_t>(current)].parent;
			}
			return false;
		}

		void RebuildWorlds(const SkeletonAsset& skeleton, const std::vector<std::int32_t>& order,
			const std::vector<glm::mat4>& localMatrices, std::vector<glm::mat4>& worldMatrices)
		{
			const int jointCount = static_cast<int>(skeleton.joints.size());
			for (const std::int32_t jointIndex : order)
			{
				if (jointIndex < 0 || jointIndex >= jointCount)
					continue;
				const int parent = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
				if (parent >= 0 && parent < jointCount)
					worldMatrices[static_cast<std::size_t>(jointIndex)] =
						worldMatrices[static_cast<std::size_t>(parent)] * localMatrices[static_cast<std::size_t>(jointIndex)];
				else
					worldMatrices[static_cast<std::size_t>(jointIndex)] = localMatrices[static_cast<std::size_t>(jointIndex)];
			}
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

		void PoseBindGet(const SkeletonAsset& skeleton, PoseSample& pose)
		{
			const std::size_t jointCount = skeleton.joints.size();
			pose.translations.resize(jointCount);
			pose.rotations.resize(jointCount);
			pose.scales.resize(jointCount);
			for (std::size_t i = 0; i < jointCount; ++i)
				DecomposeOrDefault(skeleton.joints[i].localBind, pose.translations[i], pose.rotations[i], pose.scales[i]);
		}

		void PoseClipSample(const SkeletonAsset& skeleton, const AnimationAsset* clip, float time, PoseSample& pose)
		{
			PoseBindGet(skeleton, pose);
			if (!clip || clip->channels.empty())
				return;
			const std::size_t jointCount = skeleton.joints.size();
			for (const AnimationChannel& channel : clip->channels)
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
				if (skeleton.joints[jointIndex].control)
					continue;
				const glm::vec4 value = SampleChannel(channel, time);
				switch (channel.path)
				{
				case AnimationPath::Translation:
					pose.translations[jointIndex] = { value.x, value.y, value.z };
					break;
				case AnimationPath::Rotation:
				{
					const glm::quat rotation = QuatFromVec4(value);
					const float length = glm::length(rotation);
					pose.rotations[jointIndex] = length > 0.000001f
						? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
					break;
				}
				case AnimationPath::Scale:
					pose.scales[jointIndex] = { value.x, value.y, value.z };
					break;
				}
			}
		}

		void PoseBlendBase(PoseSample& accum, float& accumWeight, const PoseSample& sample, float weight)
		{
			if (weight <= 0.000001f)
				return;
			if (accumWeight <= 0.000001f)
			{
				accum = sample;
				accumWeight = weight;
				return;
			}
			const float t = weight / (accumWeight + weight);
			for (std::size_t i = 0; i < accum.translations.size(); ++i)
			{
				accum.translations[i] = glm::mix(accum.translations[i], sample.translations[i], t);
				accum.rotations[i] = glm::normalize(glm::slerp(accum.rotations[i], sample.rotations[i], t));
				accum.scales[i] = glm::mix(accum.scales[i], sample.scales[i], t);
			}
			accumWeight += weight;
		}

		void PoseApplyAdditive(PoseSample& accum, const PoseSample& bind, const PoseSample& sample, float weight)
		{
			if (weight <= 0.000001f)
				return;
			for (std::size_t i = 0; i < accum.translations.size(); ++i)
			{
				accum.translations[i] += (sample.translations[i] - bind.translations[i]) * weight;
				const glm::quat delta = glm::normalize(sample.rotations[i] * glm::inverse(bind.rotations[i]));
				accum.rotations[i] = glm::normalize(accum.rotations[i] * glm::slerp(
					glm::quat(1.0f, 0.0f, 0.0f, 0.0f), delta, weight));
				glm::vec3 ratio(1.0f);
				for (int axis = 0; axis < 3; ++axis)
				{
					const float bindScale = bind.scales[i][axis];
					if (std::abs(bindScale) > 0.000001f)
						ratio[axis] = sample.scales[i][axis] / bindScale;
				}
				accum.scales[i] *= glm::mix(glm::vec3(1.0f), ratio, weight);
			}
		}

		bool JointMaskIncludes(const SkeletonAsset& skeleton, int jointIndex, int maskRoot, int maskDepth)
		{
			if (maskRoot < 0 || maskRoot >= static_cast<int>(skeleton.joints.size()))
				return true;
			if (jointIndex < 0 || jointIndex >= static_cast<int>(skeleton.joints.size()))
				return false;
			int current = jointIndex;
			int steps = 0;
			int guard = 0;
			while (current >= 0 && current < static_cast<int>(skeleton.joints.size()) && guard++ <= 1024)
			{
				if (current == maskRoot)
					return maskDepth < 0 || steps <= maskDepth;
				current = skeleton.joints[static_cast<std::size_t>(current)].parent;
				++steps;
			}
			return false;
		}

		void PoseBlendMasked(const SkeletonAsset& skeleton, PoseSample& accum,
			std::vector<float>& accumWeights, const PoseSample& sample, float weight,
			int maskRoot, int maskDepth, const std::vector<std::uint8_t>* boneMask)
		{
			if (weight <= 0.000001f)
				return;
			for (std::size_t i = 0; i < accum.translations.size(); ++i)
			{
				const bool masked = boneMask && i < boneMask->size()
					? (*boneMask)[i] != 0
					: JointMaskIncludes(skeleton, static_cast<int>(i), maskRoot, maskDepth);
				if (!masked)
					continue;
				const float previous = accumWeights[i];
				if (previous <= 0.000001f)
				{
					accum.translations[i] = sample.translations[i];
					accum.rotations[i] = sample.rotations[i];
					accum.scales[i] = sample.scales[i];
					accumWeights[i] = weight;
					continue;
				}
				const float t = weight / (previous + weight);
				accum.translations[i] = glm::mix(accum.translations[i], sample.translations[i], t);
				accum.rotations[i] = glm::normalize(glm::slerp(accum.rotations[i], sample.rotations[i], t));
				accum.scales[i] = glm::mix(accum.scales[i], sample.scales[i], t);
				accumWeights[i] = previous + weight;
			}
		}

		void PoseApplyAdditiveMasked(const SkeletonAsset& skeleton, PoseSample& accum,
			const PoseSample& bind, const PoseSample& sample, float weight, int maskRoot, int maskDepth,
			const std::vector<std::uint8_t>* boneMask)
		{
			if (weight <= 0.000001f)
				return;
			for (std::size_t i = 0; i < accum.translations.size(); ++i)
			{
				const bool masked = boneMask && i < boneMask->size()
					? (*boneMask)[i] != 0
					: JointMaskIncludes(skeleton, static_cast<int>(i), maskRoot, maskDepth);
				if (!masked)
					continue;
				accum.translations[i] += (sample.translations[i] - bind.translations[i]) * weight;
				const glm::quat delta = glm::normalize(sample.rotations[i] * glm::inverse(bind.rotations[i]));
				accum.rotations[i] = glm::normalize(accum.rotations[i] * glm::slerp(
					glm::quat(1.0f, 0.0f, 0.0f, 0.0f), delta, weight));
				glm::vec3 ratio(1.0f);
				for (int axis = 0; axis < 3; ++axis)
				{
					const float bindScale = bind.scales[i][axis];
					if (std::abs(bindScale) > 0.000001f)
						ratio[axis] = sample.scales[i][axis] / bindScale;
				}
				accum.scales[i] *= glm::mix(glm::vec3(1.0f), ratio, weight);
			}
		}

		void ApplyControlBindingsGet(const SkeletonAsset& skeleton, PoseSample& pose)
		{
			const InputSystem& input = InputSystemGet();
			for (std::size_t jointIndex = 0; jointIndex < skeleton.joints.size(); ++jointIndex)
			{
				const SkeletonJoint& joint = skeleton.joints[jointIndex];
				if (!joint.control)
					continue;
				for (const SkeletonControlBinding& binding : joint.controlBindings)
				{
					if (!binding.enabled || binding.inputAction.empty() ||
						binding.target != SkeletonControlBindingTarget::BoneChannel)
						continue;
					const float value = input.ValueGet(binding.inputAction) * binding.scale;
					switch (binding.channel)
					{
					case SkeletonControlChannel::PositionX: pose.translations[jointIndex].x += value; break;
					case SkeletonControlChannel::PositionY: pose.translations[jointIndex].y += value; break;
					case SkeletonControlChannel::PositionZ: pose.translations[jointIndex].z += value; break;
					case SkeletonControlChannel::RotationX:
						pose.rotations[jointIndex] = glm::normalize(pose.rotations[jointIndex] *
							glm::angleAxis(glm::radians(value), glm::vec3(1.0f, 0.0f, 0.0f)));
						break;
					case SkeletonControlChannel::RotationY:
						pose.rotations[jointIndex] = glm::normalize(pose.rotations[jointIndex] *
							glm::angleAxis(glm::radians(value), glm::vec3(0.0f, 1.0f, 0.0f)));
						break;
					case SkeletonControlChannel::RotationZ:
						pose.rotations[jointIndex] = glm::normalize(pose.rotations[jointIndex] *
							glm::angleAxis(glm::radians(value), glm::vec3(0.0f, 0.0f, 1.0f)));
						break;
					case SkeletonControlChannel::ScaleUniform:
						pose.scales[jointIndex] *= (std::max)(0.01f, 1.0f + value);
						break;
					}
				}
			}
		}

		void ApplyRigConstraintsGet(const SkeletonAsset& skeleton,
			const std::vector<std::int32_t>& order,
			const std::vector<BoneTransformOverride>* boneOverrides,
			std::vector<glm::mat4>& localMatrices,
			std::vector<glm::mat4>& worldMatrices)
		{
			if (skeleton.rigConstraints.empty())
				return;
			const int jointCount = static_cast<int>(skeleton.joints.size());
			const auto overridden = [&](int jointIndex) {
				if (!boneOverrides)
					return false;
				for (const BoneTransformOverride& boneOverride : *boneOverrides)
				{
					if (boneOverride.enabled && static_cast<int>(boneOverride.jointIndex) == jointIndex)
						return true;
				}
				return false;
			};

			for (const SkeletonRigConstraint& constraint : skeleton.rigConstraints)
			{
				if (!constraint.enabled || constraint.weight <= 0.000001f ||
					constraint.sourceBone < 0 || constraint.sourceBone >= jointCount ||
					constraint.targetBone < 0 || constraint.targetBone >= jointCount ||
					constraint.sourceBone == constraint.targetBone || overridden(constraint.targetBone))
				{
					continue;
				}
				const int target = constraint.targetBone;
				const int source = constraint.sourceBone;
				const glm::mat4 sourceWorld = worldMatrices[static_cast<std::size_t>(source)];
				glm::mat4 targetDesiredWorld = worldMatrices[static_cast<std::size_t>(target)];

				if (constraint.type == SkeletonRigConstraintType::Aim)
				{
					const glm::vec3 targetPos(worldMatrices[static_cast<std::size_t>(target)][3]);
					const glm::vec3 sourcePos(worldMatrices[static_cast<std::size_t>(source)][3]);
					const glm::vec3 toSource = sourcePos - targetPos;
					if (glm::dot(toSource, toSource) < 0.0000001f)
						continue;
					const glm::vec3 currentDir = glm::normalize(glm::vec3(
						worldMatrices[static_cast<std::size_t>(target)] * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)));
					const glm::quat aimDelta = RotationBetweenDirectionsGet(currentDir, glm::normalize(toSource));
					const glm::quat desiredWorldRotation = aimDelta * MatrixRotationGet(targetDesiredWorld);
					const glm::vec3 scale = glm::vec3(
						glm::length(glm::vec3(targetDesiredWorld[0])),
						glm::length(glm::vec3(targetDesiredWorld[1])),
						glm::length(glm::vec3(targetDesiredWorld[2])));
					targetDesiredWorld = glm::translate(glm::mat4(1.0f), targetPos) *
						glm::mat4_cast(desiredWorldRotation) *
						glm::scale(glm::mat4(1.0f), scale);
				}
				else
				{
					targetDesiredWorld = sourceWorld * constraint.offset;
				}

				const int parent = skeleton.joints[static_cast<std::size_t>(target)].parent;
				const glm::mat4 parentWorld = parent >= 0 && parent < jointCount
					? worldMatrices[static_cast<std::size_t>(parent)] : glm::mat4(1.0f);
				const glm::mat4 newLocal = glm::inverse(parentWorld) * targetDesiredWorld;
				const glm::mat4 oldLocal = localMatrices[static_cast<std::size_t>(target)];
				if (constraint.type == SkeletonRigConstraintType::Aim)
				{
					glm::vec3 oldT, newT, oldS, newS;
					glm::quat oldR, newR;
					DecomposeOrDefault(oldLocal, oldT, oldR, oldS);
					DecomposeOrDefault(newLocal, newT, newR, newS);
					const float w = glm::clamp(constraint.weight, 0.0f, 1.0f);
					localMatrices[static_cast<std::size_t>(target)] =
						glm::translate(glm::mat4(1.0f), oldT) *
						glm::mat4_cast(glm::normalize(glm::slerp(oldR, newR, w))) *
						glm::scale(glm::mat4(1.0f), oldS);
				}
				else
				{
					glm::vec3 oldT, newT, oldS, newS;
					glm::quat oldR, newR;
					DecomposeOrDefault(oldLocal, oldT, oldR, oldS);
					DecomposeOrDefault(newLocal, newT, newR, newS);
					const float w = glm::clamp(constraint.weight, 0.0f, 1.0f);
					const bool copyAll = constraint.type == SkeletonRigConstraintType::Parent;
					const glm::vec3 resultT = (copyAll || constraint.copyPosition)
						? glm::mix(oldT, newT, w) : oldT;
					const glm::quat resultR = (copyAll || constraint.copyRotation)
						? glm::normalize(glm::slerp(oldR, newR, w)) : oldR;
					const glm::vec3 resultS = (copyAll || constraint.copyScale)
						? glm::mix(oldS, newS, w) : oldS;
					localMatrices[static_cast<std::size_t>(target)] =
						glm::translate(glm::mat4(1.0f), resultT) *
						glm::mat4_cast(resultR) *
						glm::scale(glm::mat4(1.0f), resultS);
				}
				RebuildWorlds(skeleton, order, localMatrices, worldMatrices);
			}
		}

		void SetLocalRotationFromWorldDelta(const SkeletonAsset& skeleton, int jointIndex,
			const glm::quat& worldDelta, float weight,
			const std::vector<std::int32_t>& order,
			std::vector<glm::mat4>& localMatrices, std::vector<glm::mat4>& worldMatrices)
		{
			const int jointCount = static_cast<int>(skeleton.joints.size());
			const int parent = skeleton.joints[static_cast<std::size_t>(jointIndex)].parent;
			const glm::quat parentRotation = parent >= 0 && parent < jointCount
				? MatrixRotationGet(worldMatrices[static_cast<std::size_t>(parent)])
				: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			const glm::quat localDelta = glm::inverse(parentRotation) * worldDelta * parentRotation;
			const glm::quat weightedDelta = glm::normalize(glm::slerp(
				glm::quat(1.0f, 0.0f, 0.0f, 0.0f), localDelta, glm::clamp(weight, 0.0f, 1.0f)));
			glm::vec3 translation;
			glm::quat rotation;
			glm::vec3 scale;
			DecomposeOrDefault(localMatrices[static_cast<std::size_t>(jointIndex)], translation, rotation, scale);
			rotation = glm::normalize(weightedDelta * rotation);
			localMatrices[static_cast<std::size_t>(jointIndex)] =
				glm::translate(glm::mat4(1.0f), translation) *
				glm::mat4_cast(rotation) *
				glm::scale(glm::mat4(1.0f), scale);
			RebuildWorlds(skeleton, order, localMatrices, worldMatrices);
		}

		std::vector<int> BuildIkChain(const SkeletonAsset& skeleton, const SkeletonIkSolver& solver)
		{
			std::vector<int> chain;
			const int jointCount = static_cast<int>(skeleton.joints.size());
			if (solver.endBone < 0 || solver.endBone >= jointCount)
				return chain;
			const int chainLimit = solver.chainRootBone >= 0
				? jointCount : glm::clamp(solver.chainLength, 1, 8);
			int current = skeleton.joints[static_cast<std::size_t>(solver.endBone)].parent;
			int guard = 0;
			while (current >= 0 && current < jointCount && static_cast<int>(chain.size()) < (std::max)(1, chainLimit) &&
				guard++ <= jointCount)
			{
				chain.push_back(current);
				if (current == solver.chainRootBone)
					break;
				current = skeleton.joints[static_cast<std::size_t>(current)].parent;
			}
			return chain;
		}

		void ApplyIkSolversGet(const SkeletonAsset& skeleton,
			const std::vector<std::int32_t>& order,
			const std::vector<float>* ikWeights,
			const std::vector<std::uint8_t>* ikEnabled,
			std::vector<glm::mat4>& localMatrices,
			std::vector<glm::mat4>& worldMatrices)
		{
			if (skeleton.ikSolvers.empty() || skeleton.joints.empty())
				return;
			const int jointCount = static_cast<int>(skeleton.joints.size());
			for (int solverIndex = 0; solverIndex < static_cast<int>(skeleton.ikSolvers.size()); ++solverIndex)
			{
				const SkeletonIkSolver& solver = skeleton.ikSolvers[static_cast<std::size_t>(solverIndex)];
				bool enabled = solver.enabled;
				if (ikEnabled && solverIndex < static_cast<int>(ikEnabled->size()))
					enabled = (*ikEnabled)[static_cast<std::size_t>(solverIndex)] != 0;
				if (!enabled)
					continue;
				float weight = solver.weight;
				if (ikWeights && solverIndex < static_cast<int>(ikWeights->size()))
					weight = (*ikWeights)[static_cast<std::size_t>(solverIndex)];
				if (!solver.switchAction.empty())
					weight *= glm::clamp(InputSystemGet().ValueGet(solver.switchAction), 0.0f, 1.0f);
				for (const SkeletonJoint& joint : skeleton.joints)
				{
					if (!joint.control)
						continue;
					for (const SkeletonControlBinding& binding : joint.controlBindings)
					{
						if (binding.enabled && binding.target == SkeletonControlBindingTarget::IkWeight &&
							binding.targetName == solver.name && !binding.inputAction.empty())
						{
							weight *= glm::clamp(InputSystemGet().ValueGet(binding.inputAction) * binding.scale,
								0.0f, 1.0f);
						}
					}
				}
				weight = glm::clamp(weight, 0.0f, 1.0f);
				if (weight <= 0.000001f || solver.endBone < 0 || solver.endBone >= jointCount ||
					solver.targetBone < 0 || solver.targetBone >= jointCount ||
					solver.endBone == solver.targetBone)
				{
					continue;
				}
				if (JointIsDescendantOf(skeleton, solver.endBone, solver.targetBone))
					continue;

				const glm::vec3 targetPosition(worldMatrices[static_cast<std::size_t>(solver.targetBone)][3]);
				const int endBone = solver.endBone;

				if (solver.type == SkeletonIkType::Aim)
				{
					const glm::vec3 endPosition(worldMatrices[static_cast<std::size_t>(endBone)][3]);
					const glm::vec3 worldDir = targetPosition - endPosition;
					if (glm::dot(worldDir, worldDir) < 0.0000001f)
						continue;
					const glm::vec3 currentDir = glm::normalize(glm::vec3(
						worldMatrices[static_cast<std::size_t>(endBone)] * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)));
					const glm::quat delta = ClampRotationAngle(
						RotationBetweenDirectionsGet(currentDir, glm::normalize(worldDir)),
						solver.maxAngleDegrees);
					SetLocalRotationFromWorldDelta(skeleton, endBone, delta, weight, order, localMatrices, worldMatrices);
					continue;
				}

				std::vector<int> chain = BuildIkChain(skeleton, solver);
				if (chain.empty())
					continue;

				if (solver.type == SkeletonIkType::TwoBone && chain.size() >= 2)
				{
					const int midBone = chain[0];
					const int upperBone = chain[1];
					const glm::vec3 upperPos(worldMatrices[static_cast<std::size_t>(upperBone)][3]);
					const glm::vec3 midPos(worldMatrices[static_cast<std::size_t>(midBone)][3]);
					const glm::vec3 endPos(worldMatrices[static_cast<std::size_t>(endBone)][3]);
					const float length1 = glm::length(midPos - upperPos);
					const float length2 = glm::length(endPos - midPos);
					const float targetDistance = glm::length(targetPosition - upperPos);
					if (length1 > 0.0001f && length2 > 0.0001f && targetDistance > 0.0001f)
					{
						const glm::vec3 toTarget = targetPosition - upperPos;
						const glm::vec3 dir = toTarget / targetDistance;
						glm::vec3 poleDir = midPos - upperPos;
						if (solver.poleBone >= 0 && solver.poleBone < jointCount)
							poleDir = glm::vec3(worldMatrices[static_cast<std::size_t>(solver.poleBone)][3]) - upperPos;
						poleDir -= dir * glm::dot(poleDir, dir);
						if (glm::dot(poleDir, poleDir) < 0.000001f)
						{
							poleDir = glm::vec3(0.0f, 0.0f, 1.0f) - dir * dir.z;
							if (glm::dot(poleDir, poleDir) < 0.000001f)
								poleDir = glm::vec3(1.0f, 0.0f, 0.0f);
						}
						poleDir = glm::normalize(poleDir);
						const float clampedDistance = glm::clamp(targetDistance,
							std::abs(length1 - length2) + 0.0001f, length1 + length2);
						const float cosine = glm::clamp(
							(length1 * length1 + clampedDistance * clampedDistance - length2 * length2) /
							(2.0f * length1 * clampedDistance), -1.0f, 1.0f);
						const float sine = std::sqrt((std::max)(0.0f, 1.0f - cosine * cosine));
						const glm::vec3 desiredMid = upperPos + dir * (length1 * cosine) + poleDir * (length1 * sine);

						const glm::quat upperDelta = ClampRotationAngle(
							RotationBetweenDirectionsGet(midPos - upperPos, desiredMid - upperPos),
							solver.maxAngleDegrees);
						SetLocalRotationFromWorldDelta(skeleton, upperBone, upperDelta, weight, order, localMatrices, worldMatrices);
						const glm::vec3 newMid(worldMatrices[static_cast<std::size_t>(midBone)][3]);
						const glm::vec3 newEnd(worldMatrices[static_cast<std::size_t>(endBone)][3]);
						const glm::vec3 desiredEnd = solver.stretch && targetDistance > length1 + length2
							? targetPosition : targetPosition;
						const glm::quat midDelta = ClampRotationAngle(
							RotationBetweenDirectionsGet(newEnd - newMid, desiredEnd - newMid),
							solver.maxAngleDegrees);
						SetLocalRotationFromWorldDelta(skeleton, midBone, midDelta, weight, order, localMatrices, worldMatrices);
						if (solver.stretch && targetDistance > length1 + length2 + 0.0001f)
						{
							const float factor = glm::clamp(targetDistance / (length1 + length2), 1.0f, 2.0f);
							const auto scaleBone = [&](int bone) {
								glm::vec3 t, s;
								glm::quat r;
								DecomposeOrDefault(localMatrices[static_cast<std::size_t>(bone)], t, r, s);
								s *= glm::mix(1.0f, factor, weight);
								localMatrices[static_cast<std::size_t>(bone)] =
									glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
							};
							scaleBone(upperBone);
							RebuildWorlds(skeleton, order, localMatrices, worldMatrices);
							scaleBone(midBone);
							RebuildWorlds(skeleton, order, localMatrices, worldMatrices);
						}
					}
					continue;
				}

				if (solver.type == SkeletonIkType::Fabrik)
				{
					// Nodes from chain root to end; derive rotations from the solved positions.
					std::vector<int> nodes;
					nodes.push_back(endBone);
					for (const int bone : chain)
						nodes.push_back(bone);
					std::reverse(nodes.begin(), nodes.end());
					std::vector<glm::vec3> positions;
					positions.reserve(nodes.size());
					for (const int bone : nodes)
						positions.push_back(glm::vec3(worldMatrices[static_cast<std::size_t>(bone)][3]));
					std::vector<float> lengths;
					for (std::size_t i = 1; i < positions.size(); ++i)
						lengths.push_back(glm::length(positions[i] - positions[i - 1]));
					const float totalLength = lengths.empty() ? 0.0f : std::accumulate(lengths.begin(), lengths.end(), 0.0f);
					if (totalLength > 0.0001f && positions.size() >= 3)
					{
						const glm::vec3 rootPos = positions.front();
						glm::vec3 target = targetPosition;
						const float rootDistance = glm::length(target - rootPos);
						if (rootDistance > totalLength)
							target = rootPos + (target - rootPos) / rootDistance * totalLength;
						const int iterations = glm::clamp(solver.iterations, 1, 64);
						for (int iteration = 0; iteration < iterations; ++iteration)
						{
							positions.back() = target;
							for (std::size_t i = positions.size() - 1; i > 0; --i)
							{
								const glm::vec3 dir = glm::normalize(positions[i - 1] - positions[i]);
								positions[i - 1] = positions[i] + dir * lengths[i - 1];
							}
							positions.front() = rootPos;
							for (std::size_t i = 1; i < positions.size(); ++i)
							{
								const glm::vec3 dir = glm::normalize(positions[i] - positions[i - 1]);
								positions[i] = positions[i - 1] + dir * lengths[i - 1];
							}
						}
						for (std::size_t i = 0; i + 1 < nodes.size(); ++i)
						{
							const int bone = nodes[i];
							const glm::vec3 oldDir = glm::vec3(worldMatrices[static_cast<std::size_t>(nodes[i + 1])][3]) -
								glm::vec3(worldMatrices[static_cast<std::size_t>(bone)][3]);
							const glm::vec3 newDir = positions[i + 1] - positions[i];
							const glm::quat delta = ClampRotationAngle(RotationBetweenDirectionsGet(oldDir, newDir), solver.maxAngleDegrees);
							SetLocalRotationFromWorldDelta(skeleton, bone, delta, weight, order, localMatrices, worldMatrices);
						}
					}
					continue;
				}

				// CCD (default)
				const int iterations = glm::clamp(solver.iterations, 1, 64);
				for (int iteration = 0; iteration < iterations; ++iteration)
				{
					for (const int chainJoint : chain)
					{
						const glm::vec3 effector(worldMatrices[static_cast<std::size_t>(endBone)][3]);
						const glm::vec3 target = targetPosition;
						if (glm::length(target - effector) < 0.0001f)
							break;
						const glm::vec3 jointPosition(worldMatrices[static_cast<std::size_t>(chainJoint)][3]);
						const glm::vec3 toEffector = effector - jointPosition;
						const glm::vec3 toTarget = target - jointPosition;
						if (glm::dot(toEffector, toEffector) < 0.000001f ||
							glm::dot(toTarget, toTarget) < 0.000001f)
						{
							continue;
						}
						glm::quat delta = ClampRotationAngle(
							RotationBetweenDirectionsGet(toEffector, toTarget), solver.maxAngleDegrees);
						if (std::abs(delta.w) > 0.999999f)
							continue;
						SetLocalRotationFromWorldDelta(skeleton, chainJoint, delta, weight, order, localMatrices, worldMatrices);
					}
					const glm::vec3 effector(worldMatrices[static_cast<std::size_t>(endBone)][3]);
					if (glm::length(targetPosition - effector) < 0.0001f)
						break;
				}
			}
		}

		void EvaluateJointWorldsLayered(const SkeletonAsset& skeleton,
			const std::vector<PoseLayerInput>& layers,
			const std::vector<BoneTransformOverride>* boneOverrides,
			const std::vector<BoneTransformOverride>* physicsOverrides,
			bool applyPhysicsOverrides,
			const std::vector<float>* ikWeights,
			const std::vector<std::uint8_t>* ikEnabled,
			std::vector<glm::mat4>& outWorldMatrices)
		{
			const std::size_t jointCount = skeleton.joints.size();
			outWorldMatrices.resize(jointCount);
			if (jointCount == 0)
				return;

			thread_local PoseSample bindPose;
			thread_local PoseSample resultPose;
			thread_local PoseSample layerPose;
			thread_local std::vector<glm::mat4> localMatrices;
			thread_local std::vector<std::int32_t> order;

			PoseBindGet(skeleton, bindPose);
			resultPose = bindPose;

			thread_local std::vector<float> jointWeights;
			jointWeights.assign(jointCount, 0.0f);
			for (const PoseLayerInput& layer : layers)
			{
				if (!layer.Clip || layer.Weight <= 0.000001f || layer.Additive)
					continue;
				PoseClipSample(skeleton, layer.Clip, layer.Time, layerPose);
				PoseBlendMasked(skeleton, resultPose, jointWeights, layerPose, layer.Weight,
					layer.MaskRootBone, layer.MaskDepth, layer.BoneMask);
			}
			for (const PoseLayerInput& layer : layers)
			{
				if (!layer.Clip || layer.Weight <= 0.000001f || !layer.Additive)
					continue;
				PoseClipSample(skeleton, layer.Clip, layer.Time, layerPose);
				PoseApplyAdditiveMasked(skeleton, resultPose, bindPose, layerPose, layer.Weight,
					layer.MaskRootBone, layer.MaskDepth, layer.BoneMask);
			}

			ApplyControlBindingsGet(skeleton, resultPose);

			localMatrices.resize(jointCount);
			for (std::size_t i = 0; i < jointCount; ++i)
			{
				localMatrices[i] = glm::translate(glm::mat4(1.0f), resultPose.translations[i])
					* glm::mat4_cast(resultPose.rotations[i])
					* glm::scale(glm::mat4(1.0f), resultPose.scales[i]);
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
			if (applyPhysicsOverrides && physicsOverrides)
			{
				for (const BoneTransformOverride& boneOverride : *physicsOverrides)
				{
					if (boneOverride.enabled && boneOverride.jointIndex < jointCount)
						localMatrices[boneOverride.jointIndex] = boneOverride.localTransform;
				}
			}

			BuildEvaluationOrder(skeleton, order);
			RebuildWorlds(skeleton, order, localMatrices, outWorldMatrices);
			ApplyRigConstraintsGet(skeleton, order, boneOverrides, localMatrices, outWorldMatrices);
			ApplyIkSolversGet(skeleton, order, ikWeights, ikEnabled, localMatrices, outWorldMatrices);
		}

		float ClipDurationGet(const AssetRegistry& assets, const ModelAsset* model, AssetId clipId)
		{
			const AssetId resolved = clipId != INVALID_ASSET_ID ? clipId : (model ? model->primaryAnimationId : INVALID_ASSET_ID);
			const AnimationAsset* clip = assets.AnimationTryGet(resolved);
			return clip ? clip->duration : 0.0f;
		}

		float ParameterValueGet(const AnimationComponent& animation, const std::string& name, float fallback = 0.0f)
		{
			if (name.empty())
				return fallback;
			for (const AnimationParameter& parameter : animation.Parameters)
			{
				if (parameter.Name == name)
					return parameter.Value;
			}
			return fallback;
		}

		float StatePlaybackSpeedGet(const AnimationComponent& animation, const AnimationState& state)
		{
			float multiplier = 1.0f;
			if (!state.SpeedParameter.empty())
			{
				for (const AnimationParameter& parameter : animation.Parameters)
				{
					if (parameter.Name == state.SpeedParameter)
					{
						multiplier = (std::max)(0.0f, parameter.Value);
						break;
					}
				}
			}
			return multiplier;
		}

		float LayerTimeForClipGet(const AnimationState& state, AssetId clipId,
			const AssetRegistry& assets, const ModelAsset* model, float time)
		{
			const float duration = ClipDurationGet(assets, model, clipId);
			if (duration <= 0.0f)
				return time;
			if (state.Loop)
			{
				float wrapped = std::fmod(time, duration);
				if (wrapped < 0.0f)
					wrapped += duration;
				return wrapped;
			}
			return std::clamp(time, 0.0f, duration);
		}

		void SampleTimeAdvance(const AnimationState& state, float clipDuration, float deltaTime,
			bool advanceTime, float& time, float speedMultiplier = 1.0f)
		{
			if (!advanceTime || clipDuration <= 0.0f)
				return;
			time += deltaTime * state.Speed * speedMultiplier;
			if (state.Loop)
			{
				time = std::fmod(time, clipDuration);
				if (time < 0.0f)
					time += clipDuration;
			}
			else
			{
				time = std::clamp(time, 0.0f, clipDuration);
			}
		}

		float LayerTimeGet(const AnimationComponent& animation, const AnimationState& state,
			const AssetRegistry& assets, const ModelAsset* model, float time)
		{
			return LayerTimeForClipGet(state, state.Clip, assets, model, time);
		}

		float StateClipDurationGet(const AssetRegistry& assets, const ModelAsset* model, const AnimationState& state)
		{
			float duration = ClipDurationGet(assets, model, state.Clip);
			duration = (std::max)(duration, state.SecondClip != INVALID_ASSET_ID
				? ClipDurationGet(assets, model, state.SecondClip) : 0.0f);
			duration = (std::max)(duration, state.ThirdClip != INVALID_ASSET_ID
				? ClipDurationGet(assets, model, state.ThirdClip) : 0.0f);
			duration = (std::max)(duration, state.FourthClip != INVALID_ASSET_ID
				? ClipDurationGet(assets, model, state.FourthClip) : 0.0f);
			return duration;
		}

		void BuildPoseLayersFromComponent(const SkeletonAsset& skeleton,
			const AnimationComponent* animation,
			const ModelAsset* model,
			const AssetRegistry& assets,
			std::vector<PoseLayerInput>& layers)
		{
			layers.clear();
			if (!animation || !AnimationPoseActive(animation))
				return;
			if (animation->States.empty())
			{
				const AssetId clipId = animation->Animation != INVALID_ASSET_ID
					? animation->Animation : (model ? model->primaryAnimationId : INVALID_ASSET_ID);
				if (const AnimationAsset* clip = assets.AnimationTryGet(clipId))
					layers.push_back({ clip, animation->Time, 1.0f, false, -1, -1 });
				return;
			}

			const auto findState = [&](const std::string& name) -> const AnimationState* {
				for (const AnimationState& state : animation->States)
				{
					if (state.Name == name)
						return &state;
				}
				return nullptr;
			};
			const AnimationState* current = findState(animation->CurrentState);
			if (!current && !animation->States.empty())
				current = &animation->States.front();
			if (!current)
				return;

			const auto pushClip = [&](AssetId clipId, float time, float weight, bool additive,
				int maskRoot = -1, int maskDepth = -1,
				const std::vector<std::uint8_t>* boneMask = nullptr) {
				if (weight <= 0.000001f)
					return;
				const AssetId resolved = clipId != INVALID_ASSET_ID ? clipId : (model ? model->primaryAnimationId : INVALID_ASSET_ID);
				if (const AnimationAsset* clip = assets.AnimationTryGet(resolved))
					layers.push_back({ clip, time, weight, additive, maskRoot, maskDepth, boneMask });
			};
			const auto pushState = [&](const AnimationState& state, float stateTime, float weight) {
				if (weight <= 0.000001f || state.BindPose)
					return;
				if (!state.BlendNodes.empty())
				{
					const float px = state.BlendParameter.empty() ? 0.0f :
						ParameterValueGet(*animation, state.BlendParameter, 0.0f);
					const float py = state.BlendParameterY.empty() ? 0.0f :
						ParameterValueGet(*animation, state.BlendParameterY, 0.0f);
					std::vector<float> nodeWeights;
					nodeWeights.reserve(state.BlendNodes.size());
					float total = 0.0f;
					for (const AnimationBlendNode& node : state.BlendNodes)
					{
						const float dx = node.X - px;
						const float dy = node.Y - py;
						const float nodeWeight = 1.0f / (0.02f + dx * dx + dy * dy);
						nodeWeights.push_back(nodeWeight);
						total += nodeWeight;
					}
					if (total > 0.000001f)
					{
						for (std::size_t nodeIndex = 0; nodeIndex < state.BlendNodes.size(); ++nodeIndex)
						{
							const AssetId clipId = state.BlendNodes[nodeIndex].Clip != INVALID_ASSET_ID
								? state.BlendNodes[nodeIndex].Clip : state.Clip;
							const float time = LayerTimeForClipGet(state, clipId, assets, model, stateTime);
							pushClip(clipId, time, weight * nodeWeights[nodeIndex] / total, false);
						}
						return;
					}
				}
				const AssetId clipA = state.Clip != INVALID_ASSET_ID ? state.Clip
					: (model ? model->primaryAnimationId : INVALID_ASSET_ID);
				const bool blend2D = state.SecondClip != INVALID_ASSET_ID &&
					!state.BlendParameterY.empty() && !state.BlendParameter.empty();
				if (blend2D)
				{
					const float x = glm::clamp(ParameterValueGet(*animation, state.BlendParameter, 0.0f), 0.0f, 1.0f);
					const float y = glm::clamp(ParameterValueGet(*animation, state.BlendParameterY, 0.0f), 0.0f, 1.0f);
					const AssetId clipB = state.SecondClip;
					const AssetId clipC = state.ThirdClip != INVALID_ASSET_ID ? state.ThirdClip : clipA;
					const AssetId clipD = state.FourthClip != INVALID_ASSET_ID ? state.FourthClip : clipC;
					const AssetId clips[4] = { clipA, clipB, clipC, clipD };
					const float weights[4] = {
						(1.0f - x) * (1.0f - y), x * (1.0f - y),
						(1.0f - x) * y, x * y
					};
					for (int corner = 0; corner < 4; ++corner)
					{
						if (weights[corner] <= 0.000001f)
							continue;
						const float time = LayerTimeForClipGet(state, clips[corner], assets, model, stateTime);
						pushClip(clips[corner], time, weight * weights[corner], false);
					}
					return;
				}
				const bool blending = state.SecondClip != INVALID_ASSET_ID && !state.BlendParameter.empty();
				const float blend = blending
					? glm::clamp(ParameterValueGet(*animation, state.BlendParameter, 0.0f), 0.0f, 1.0f) : 0.0f;
				const float timeA = LayerTimeForClipGet(state, clipA, assets, model, stateTime);
				pushClip(clipA, timeA, weight * (blending ? 1.0f - blend : 1.0f), false);
				if (blending)
				{
					const float timeB = LayerTimeForClipGet(state, state.SecondClip, assets, model, stateTime);
					pushClip(state.SecondClip, timeB, weight * blend, false);
				}
			};

			const bool transitioning = !animation->PreviousState.empty() &&
				animation->TransitionDuration > 0.000001f &&
				animation->TransitionElapsed < animation->TransitionDuration;
			if (transitioning)
			{
				float alpha = glm::clamp(animation->TransitionElapsed / animation->TransitionDuration, 0.0f, 1.0f);
				if (animation->TransitionEasing == AnimationTransitionEasing::SmoothStep)
					alpha = alpha * alpha * (3.0f - 2.0f * alpha);
				if (const AnimationState* previous = findState(animation->PreviousState))
					pushState(*previous, animation->PreviousTime, 1.0f - alpha);
				pushState(*current, animation->Time, alpha);
			}
			else
			{
				pushState(*current, animation->Time, 1.0f);
			}

			for (const AnimationLayer& layer : animation->Layers)
			{
				if (!layer.Enabled || layer.Weight <= 0.000001f)
					continue;
				float weight = layer.Weight;
				if (!layer.BlendParameter.empty())
					weight *= glm::clamp(ParameterValueGet(*animation, layer.BlendParameter, 1.0f), 0.0f, 1.0f);
				const float duration = ClipDurationGet(assets, model, layer.Clip);
				float time = animation->Time;
				if (duration > 0.0f)
				{
					time = std::fmod(time, duration);
					if (time < 0.0f)
						time += duration;
				}
				pushClip(layer.Clip, time, weight, layer.Additive, layer.MaskRootBone, layer.MaskDepth,
					layer.BoneMask.empty() ? nullptr : &layer.BoneMask);
			}
		}

		const AnimationState* StateFind(const AnimationComponent& animation, const std::string& name)
		{
			for (const AnimationState& state : animation.States)
			{
				if (state.Name == name)
					return &state;
			}
			return nullptr;
		}

		AnimationParameter* ParameterFind(AnimationComponent& animation, const std::string& name)
		{
			for (AnimationParameter& parameter : animation.Parameters)
			{
				if (parameter.Name == name)
					return &parameter;
			}
			return nullptr;
		}

		const AnimationParameter* ParameterFind(const AnimationComponent& animation, const std::string& name)
		{
			for (const AnimationParameter& parameter : animation.Parameters)
			{
				if (parameter.Name == name)
					return &parameter;
			}
			return nullptr;
		}

		bool ConditionEvaluate(const AnimationComponent& animation, const std::string& parameterName,
			AnimationTransitionCompare compare, float threshold)
		{
			if (parameterName.empty())
				return true;
			const AnimationParameter* parameter = ParameterFind(animation, parameterName);
			if (!parameter)
				return false;
			switch (compare)
			{
			case AnimationTransitionCompare::Greater: return parameter->Value > threshold;
			case AnimationTransitionCompare::Less: return parameter->Value < threshold;
			case AnimationTransitionCompare::True: return parameter->Value != 0.0f;
			case AnimationTransitionCompare::False: return parameter->Value == 0.0f;
			case AnimationTransitionCompare::Trigger: return parameter->Value != 0.0f;
			}
			return false;
		}

		bool TransitionConditionMet(const AnimationTransition& transition, const AnimationComponent& animation)
		{
			if (transition.Conditions.empty())
				return ConditionEvaluate(animation, transition.Parameter, transition.Compare, transition.Threshold);
			if (transition.AllConditions)
			{
				for (const AnimationTransitionCondition& condition : transition.Conditions)
				{
					if (!ConditionEvaluate(animation, condition.Parameter, condition.Compare, condition.Threshold))
						return false;
				}
				return !transition.Conditions.empty();
			}
			for (const AnimationTransitionCondition& condition : transition.Conditions)
			{
				if (ConditionEvaluate(animation, condition.Parameter, condition.Compare, condition.Threshold))
					return true;
			}
			return false;
		}

		void TransitionConsumeTriggers(const AnimationTransition& transition, AnimationComponent& animation)
		{
			auto consume = [&](const std::string& parameterName, AnimationTransitionCompare compare) {
				if (compare != AnimationTransitionCompare::Trigger || parameterName.empty())
					return;
				if (AnimationParameter* parameter = ParameterFind(animation, parameterName))
					parameter->Value = 0.0f;
			};
			if (transition.Conditions.empty())
			{
				consume(transition.Parameter, transition.Compare);
				return;
			}
			for (const AnimationTransitionCondition& condition : transition.Conditions)
				consume(condition.Parameter, condition.Compare);
		}

		bool TransitionExitTimeMet(const AnimationTransition& transition, const AnimationState& current,
			float currentTime, const AssetRegistry& assets, const ModelAsset* model)
		{
			if (transition.ExitTime < 0.0f)
				return true;
			const float duration = StateClipDurationGet(assets, model, current);
			if (duration <= 0.000001f)
				return true;
			const float normalized = currentTime / duration;
			return normalized >= transition.ExitTime;
		}

		const AnimationEventDefinition* EventDefinitionFind(const AnimationComponent& animation,
			const std::string& name)
		{
			for (const AnimationEventDefinition& definition : animation.EventDefinitions)
			{
				if (definition.Name == name)
					return &definition;
			}
			return nullptr;
		}

		const char* EventSourceLabel(AnimationEventSourceType source)
		{
			switch (source)
			{
			case AnimationEventSourceType::StateTime: return "StateTime";
			case AnimationEventSourceType::StateEnter: return "StateEnter";
			case AnimationEventSourceType::StateExit: return "StateExit";
			case AnimationEventSourceType::TransitionStart: return "TransitionStart";
			case AnimationEventSourceType::TransitionEnd: return "TransitionEnd";
			case AnimationEventSourceType::GraphEnter: return "GraphEnter";
			case AnimationEventSourceType::GraphExit: return "GraphExit";
			case AnimationEventSourceType::Manual: return "Manual";
			}
			return "Event";
		}

		void EventRecordEnqueue(AnimationComponent& animation, AnimationEventRecord record,
			const std::string& sourceLabel)
		{
			record.Sequence = animation.EventSequence++;
			record.SourceLabel = sourceLabel;
			record.Consumed = false;
			animation.ActiveEventRecords.push_back(record);
			animation.EventTrace.push_back(record);
			if (animation.EventTrace.size() > 32)
				animation.EventTrace.erase(animation.EventTrace.begin(),
					animation.EventTrace.begin() + static_cast<std::ptrdiff_t>(animation.EventTrace.size() - 32));
		}

		void EventBindingsDispatch(AnimationComponent& animation, AnimationEventSourceType source,
			const std::string& stateName, int transitionIndex)
		{
			for (const AnimationEventBinding& binding : animation.EventBindings)
			{
				if (!binding.Enabled || binding.Source != source || binding.Event.empty())
					continue;
				if ((source == AnimationEventSourceType::StateEnter ||
					source == AnimationEventSourceType::StateExit) &&
					!binding.SourceState.empty() && binding.SourceState != stateName)
					continue;
				if ((source == AnimationEventSourceType::TransitionStart ||
					source == AnimationEventSourceType::TransitionEnd) &&
					binding.TransitionIndex >= 0 && binding.TransitionIndex != transitionIndex)
					continue;
				if (binding.UseCondition && !ConditionEvaluate(animation, binding.ConditionParameter,
					binding.ConditionCompare, binding.ConditionThreshold))
					continue;
				const AnimationEventDefinition* definition = EventDefinitionFind(animation, binding.Event);
				if (!definition || !definition->Enabled)
					continue;
				AnimationEventRecord record;
				record.Name = definition->Name;
				record.PayloadType = definition->PayloadType;
				record.Payload = binding.UsePayloadOverride ? binding.PayloadOverride : definition->DefaultPayload;
				record.Priority = definition->Priority;
				record.Source = source;
				std::string label;
				if (source == AnimationEventSourceType::StateEnter ||
					source == AnimationEventSourceType::StateExit)
					label = stateName;
				else if (source == AnimationEventSourceType::TransitionStart ||
					source == AnimationEventSourceType::TransitionEnd)
					label = transitionIndex >= 0 ? "Transition #" + std::to_string(transitionIndex) : "Any Transition";
				else
					label = EventSourceLabel(source);
				EventRecordEnqueue(animation, record, label);
			}
		}

		void EventsCollect(AnimationComponent& animation, const AnimationState& state,
			float previousTime, float currentTime, bool looped)
		{
			for (const AnimationStateEvent& event : state.Events)
			{
				if (!event.Enabled || event.Name.empty())
					continue;
				bool hit = false;
				if (looped)
				{
					if (currentTime >= previousTime)
						hit = event.Time >= previousTime && event.Time <= currentTime;
					else
						hit = event.Time >= previousTime || event.Time <= currentTime;
				}
				else
				{
					hit = event.Time > previousTime && event.Time <= currentTime;
				}
				if (!hit)
					continue;
				const AnimationEventDefinition* definition = EventDefinitionFind(animation, event.Name);
				if (definition && !definition->Enabled)
					continue;
				AnimationEventRecord record;
				record.Name = event.Name;
				record.PayloadType = definition ? definition->PayloadType : event.PayloadType;
				record.Payload = !event.Payload.empty() ? event.Payload
					: (definition ? definition->DefaultPayload : std::string());
				record.Priority = event.Priority + (definition ? definition->Priority : 0);
				record.Source = AnimationEventSourceType::StateTime;
				EventRecordEnqueue(animation, record, state.Name);
			}
		}

		void EventTimeBindingsCollect(AnimationComponent& animation, const AnimationState& state,
			float previousTime, float currentTime, bool looped)
		{
			for (const AnimationEventBinding& binding : animation.EventBindings)
			{
				if (!binding.Enabled || binding.Source != AnimationEventSourceType::StateTime ||
					binding.Event.empty())
					continue;
				if (!binding.SourceState.empty() && binding.SourceState != state.Name)
					continue;
				bool hit = false;
				if (looped)
				{
					if (currentTime >= previousTime)
						hit = binding.Time >= previousTime && binding.Time <= currentTime;
					else
						hit = binding.Time >= previousTime || binding.Time <= currentTime;
				}
				else
				{
					hit = binding.Time > previousTime && binding.Time <= currentTime;
				}
				if (!hit)
					continue;
				if (binding.UseCondition && !ConditionEvaluate(animation, binding.ConditionParameter,
					binding.ConditionCompare, binding.ConditionThreshold))
					continue;
				const AnimationEventDefinition* definition = EventDefinitionFind(animation, binding.Event);
				if (!definition || !definition->Enabled)
					continue;
				AnimationEventRecord record;
				record.Name = definition->Name;
				record.PayloadType = definition->PayloadType;
				record.Payload = binding.UsePayloadOverride ? binding.PayloadOverride : definition->DefaultPayload;
				record.Priority = definition->Priority;
				record.Source = AnimationEventSourceType::StateTime;
				EventRecordEnqueue(animation, record, state.Name);
			}
		}

		void EventDispatchFinalize(AnimationComponent& animation)
		{
			std::stable_sort(animation.ActiveEventRecords.begin(), animation.ActiveEventRecords.end(),
				[](const AnimationEventRecord& left, const AnimationEventRecord& right) {
					if (left.Priority != right.Priority)
						return left.Priority > right.Priority;
					return left.Sequence < right.Sequence;
				});
			animation.ActiveEvents.clear();
			animation.ActiveEventPayloads.clear();
			animation.ActiveEvents.reserve(animation.ActiveEventRecords.size());
			animation.ActiveEventPayloads.reserve(animation.ActiveEventRecords.size());
			for (const AnimationEventRecord& record : animation.ActiveEventRecords)
			{
				animation.ActiveEvents.push_back(record.Name);
				animation.ActiveEventPayloads.push_back(record.Payload);
			}
		}

		bool EventPayloadValidateInternal(AnimationEventPayloadType type, const std::string& payload,
			std::string* outIssue)
		{
			if (payload.empty())
				return true;
			std::string issue;
			bool valid = true;
			switch (type)
			{
			case AnimationEventPayloadType::String:
				break;
			case AnimationEventPayloadType::Float:
			{
				char* end = nullptr;
				std::strtof(payload.c_str(), &end);
				valid = end && end != payload.c_str() && *end == '\0';
				if (!valid)
					issue = "expected a float";
				break;
			}
			case AnimationEventPayloadType::Int:
			{
				char* end = nullptr;
				std::strtol(payload.c_str(), &end, 10);
				valid = end && end != payload.c_str() && *end == '\0';
				if (!valid)
					issue = "expected an integer";
				break;
			}
			case AnimationEventPayloadType::Bool:
			{
				std::string lower = payload;
				for (char& character : lower)
					character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
				valid = lower == "true" || lower == "false" || lower == "1" || lower == "0";
				if (!valid)
					issue = "expected true/false or 1/0";
				break;
			}
			case AnimationEventPayloadType::Vector2:
			case AnimationEventPayloadType::Vector3:
			{
				std::string text = payload;
				for (char& character : text)
				{
					if (character == ',')
						character = ' ';
				}
				std::istringstream stream(text);
				const int components = type == AnimationEventPayloadType::Vector2 ? 2 : 3;
				for (int component = 0; component < components; ++component)
				{
					float value = 0.0f;
					if (!(stream >> value))
					{
						valid = false;
						break;
					}
				}
				std::string extra;
				if (valid && (stream >> extra))
					valid = false;
				if (!valid)
					issue = type == AnimationEventPayloadType::Vector2 ? "expected two floats" : "expected three floats";
				break;
			}
			}
			if (!valid && outIssue)
				*outIssue = issue;
			return valid;
		}

		void EventGraphValidateInternal(const AnimationComponent& animation,
			std::vector<std::string>& outIssues)
		{
			outIssues.clear();
			std::set<std::string> definitions;
			std::set<std::string> parameters;
			std::set<std::string> states;
			for (const AnimationParameter& parameter : animation.Parameters)
				parameters.insert(parameter.Name);
			for (const AnimationState& state : animation.States)
				states.insert(state.Name);
			for (std::size_t index = 0; index < animation.EventDefinitions.size(); ++index)
			{
				const AnimationEventDefinition& definition = animation.EventDefinitions[index];
				const std::string prefix = "Event definition #" + std::to_string(index) +
					(definition.Name.empty() ? std::string() : " '" + definition.Name + "'");
				if (definition.Name.empty())
				{
					outIssues.push_back(prefix + ": name is empty.");
					continue;
				}
				if (!definitions.insert(definition.Name).second)
					outIssues.push_back(prefix + ": duplicate definition name.");
				std::string issue;
				if (!EventPayloadValidateInternal(definition.PayloadType, definition.DefaultPayload, &issue))
					outIssues.push_back(prefix + ": default payload '" + definition.DefaultPayload + "' " + issue + ".");
			}
			for (std::size_t index = 0; index < animation.EventBindings.size(); ++index)
			{
				const AnimationEventBinding& binding = animation.EventBindings[index];
				const std::string prefix = "Event edge #" + std::to_string(index) +
					(binding.Event.empty() ? std::string() : " -> '" + binding.Event + "'");
				if (binding.Event.empty())
				{
					outIssues.push_back(prefix + ": target event is empty.");
					continue;
				}
				const AnimationEventDefinition* definition = EventDefinitionFind(animation, binding.Event);
				if (!definition)
				{
					outIssues.push_back(prefix + ": orphan reference (event definition not found).");
					continue;
				}
				const bool stateSource = binding.Source == AnimationEventSourceType::StateEnter ||
					binding.Source == AnimationEventSourceType::StateExit ||
					binding.Source == AnimationEventSourceType::StateTime;
				if (stateSource && !binding.SourceState.empty() && !states.contains(binding.SourceState))
					outIssues.push_back(prefix + ": source state '" + binding.SourceState + "' does not exist.");
				if ((binding.Source == AnimationEventSourceType::StateEnter ||
					binding.Source == AnimationEventSourceType::StateExit) &&
					binding.SourceState.empty() && animation.States.empty())
					outIssues.push_back(prefix + ": source state is empty and no states exist.");
				if (binding.Source == AnimationEventSourceType::TransitionStart ||
					binding.Source == AnimationEventSourceType::TransitionEnd)
				{
					if (binding.TransitionIndex < -1 ||
						binding.TransitionIndex >= static_cast<int>(animation.Transitions.size()))
						outIssues.push_back(prefix + ": transition index " +
							std::to_string(binding.TransitionIndex) + " is out of range.");
				}
				if (binding.UseCondition && !binding.ConditionParameter.empty() &&
					!parameters.contains(binding.ConditionParameter))
					outIssues.push_back(prefix + ": condition parameter '" + binding.ConditionParameter +
						"' does not exist.");
				if (binding.UsePayloadOverride)
				{
					std::string issue;
					if (!EventPayloadValidateInternal(definition->PayloadType, binding.PayloadOverride, &issue))
						outIssues.push_back(prefix + ": payload override '" + binding.PayloadOverride + "' " + issue + ".");
				}
			}
			for (std::size_t stateIndex = 0; stateIndex < animation.States.size(); ++stateIndex)
			{
				const AnimationState& state = animation.States[stateIndex];
				for (std::size_t eventIndex = 0; eventIndex < state.Events.size(); ++eventIndex)
				{
					const AnimationStateEvent& event = state.Events[eventIndex];
					const std::string prefix = "State '" + state.Name + "' event #" +
						std::to_string(eventIndex);
					if (event.Name.empty())
					{
						outIssues.push_back(prefix + ": name is empty.");
						continue;
					}
					for (std::size_t other = 0; other < eventIndex; ++other)
					{
						const AnimationStateEvent& previous = state.Events[other];
						if (previous.Name == event.Name && std::abs(previous.Time - event.Time) < 0.0001f)
							outIssues.push_back(prefix + ": duplicate event '" + event.Name +
								"' at time " + std::to_string(event.Time) + ".");
					}
					const AnimationEventDefinition* definition = EventDefinitionFind(animation, event.Name);
					const AnimationEventPayloadType type = definition ? definition->PayloadType : event.PayloadType;
					std::string issue;
					if (!EventPayloadValidateInternal(type, event.Payload, &issue))
						outIssues.push_back(prefix + " '" + event.Name + "': payload '" + event.Payload + "' " + issue + ".");
				}
			}
			for (std::size_t transitionIndex = 0; transitionIndex < animation.Transitions.size(); ++transitionIndex)
			{
				const AnimationTransition& transition = animation.Transitions[transitionIndex];
				const std::string prefix = "Transition #" + std::to_string(transitionIndex);
				if (!transition.ToState.empty() && !states.contains(transition.ToState))
					outIssues.push_back(prefix + ": destination state '" + transition.ToState + "' does not exist.");
				if (!transition.FromState.empty() && !states.contains(transition.FromState))
					outIssues.push_back(prefix + ": source state '" + transition.FromState + "' does not exist.");
				for (const AnimationTransitionCondition& condition : transition.Conditions)
				{
					if (!condition.Parameter.empty() && !parameters.contains(condition.Parameter))
						outIssues.push_back(prefix + ": condition parameter '" + condition.Parameter +
							"' does not exist.");
				}
				if (transition.Conditions.empty() && !transition.Parameter.empty() &&
					!parameters.contains(transition.Parameter))
					outIssues.push_back(prefix + ": parameter '" + transition.Parameter + "' does not exist.");
			}
		}
	}

	glm::vec4 SampleAnimationChannel(const AnimationChannel& channel, float time)
	{
		return SampleChannel(channel, time);
	}

	bool AnimationRetargetHumanoid(const SkeletonAsset& sourceSkeleton,
		const SkeletonAsset& targetSkeleton, const AnimationAsset& sourceClip,
		AnimationAsset& outClip, const AnimationRetargetOptions& options,
		AnimationRetargetResult* outResult)
	{
		outClip = {};
		if (outResult)
			*outResult = {};
		const int sourceBoneCount = static_cast<int>(sourceSkeleton.joints.size());
		const int targetBoneCount = static_cast<int>(targetSkeleton.joints.size());
		if (sourceBoneCount == 0 || targetBoneCount == 0 || sourceClip.channels.empty() ||
			!sourceSkeleton.humanoid.assigned || !targetSkeleton.humanoid.assigned)
		{
			return false;
		}
		const int SkeletonHumanoidProfile::* roles[] = {
			&SkeletonHumanoidProfile::hips, &SkeletonHumanoidProfile::spine,
			&SkeletonHumanoidProfile::chest, &SkeletonHumanoidProfile::neck,
			&SkeletonHumanoidProfile::head, &SkeletonHumanoidProfile::leftShoulder,
			&SkeletonHumanoidProfile::leftUpperArm, &SkeletonHumanoidProfile::leftLowerArm,
			&SkeletonHumanoidProfile::leftHand, &SkeletonHumanoidProfile::rightShoulder,
			&SkeletonHumanoidProfile::rightUpperArm, &SkeletonHumanoidProfile::rightLowerArm,
			&SkeletonHumanoidProfile::rightHand, &SkeletonHumanoidProfile::leftUpperLeg,
			&SkeletonHumanoidProfile::leftLowerLeg, &SkeletonHumanoidProfile::leftFoot,
			&SkeletonHumanoidProfile::rightUpperLeg, &SkeletonHumanoidProfile::rightLowerLeg,
			&SkeletonHumanoidProfile::rightFoot,
		};
		const char* roleNames[] = {
			"hips", "spine", "chest", "neck", "head",
			"left shoulder", "left upper arm", "left lower arm", "left hand",
			"right shoulder", "right upper arm", "right lower arm", "right hand",
			"left upper leg", "left lower leg", "left foot",
			"right upper leg", "right lower leg", "right foot",
		};
		const bool required[] = {
			true, false, false, false, false,
			false, true, true, true,
			false, true, true, true,
			true, true, true, true, true, true,
		};
		constexpr int roleCount = static_cast<int>(sizeof(roleNames) / sizeof(roleNames[0]));
		std::vector<int> targetToSource(static_cast<std::size_t>(targetBoneCount), -1);
		int mappedRoles = 0;
		std::string missingRoles;
		for (int role = 0; role < roleCount; ++role)
		{
			const int sourceBone = sourceSkeleton.humanoid.*roles[role];
			const int targetBone = targetSkeleton.humanoid.*roles[role];
			const bool sourceValid = sourceBone >= 0 && sourceBone < sourceBoneCount &&
				!sourceSkeleton.joints[static_cast<std::size_t>(sourceBone)].control;
			const bool targetValid = targetBone >= 0 && targetBone < targetBoneCount &&
				!targetSkeleton.joints[static_cast<std::size_t>(targetBone)].control;
			if (!sourceValid || !targetValid)
			{
				if (required[role] || sourceValid || targetValid)
				{
					if (!missingRoles.empty())
						missingRoles += ", ";
					missingRoles += roleNames[role];
				}
				continue;
			}
			if (targetToSource[static_cast<std::size_t>(targetBone)] >= 0)
				continue;
			targetToSource[static_cast<std::size_t>(targetBone)] = sourceBone;
			++mappedRoles;
		}
		if (outResult)
		{
			outResult->MappedRoles = mappedRoles;
			outResult->TargetBoneCount = targetBoneCount;
			outResult->SourceBoneCount = sourceBoneCount;
			outResult->MissingRoles = missingRoles;
		}
		if (mappedRoles == 0)
			return false;

		const auto orderGet = [](const SkeletonAsset& skeleton) {
			const int count = static_cast<int>(skeleton.joints.size());
			std::vector<int> order;
			order.reserve(static_cast<std::size_t>(count));
			if (skeleton.evaluationOrder.size() == skeleton.joints.size())
			{
				for (const std::int32_t index : skeleton.evaluationOrder)
					order.push_back(index);
				return order;
			}
			std::vector<std::uint8_t> added(static_cast<std::size_t>(count), 0);
			const int guardLimit = count * count + 8;
			for (int guard = 0; guard < guardLimit && static_cast<int>(order.size()) < count; ++guard)
			{
				bool progress = false;
				for (int index = 0; index < count; ++index)
				{
					if (added[static_cast<std::size_t>(index)])
						continue;
					const int parent = skeleton.joints[static_cast<std::size_t>(index)].parent;
					if (parent < 0 || parent >= count || added[static_cast<std::size_t>(parent)])
					{
						order.push_back(index);
						added[static_cast<std::size_t>(index)] = 1;
						progress = true;
					}
				}
				if (!progress)
					break;
			}
			for (int index = 0; index < count; ++index)
			{
				if (!added[static_cast<std::size_t>(index)])
					order.push_back(index);
			}
			return order;
		};
		const std::vector<int> sourceOrder = orderGet(sourceSkeleton);
		const std::vector<int> targetOrder = orderGet(targetSkeleton);

		std::vector<glm::vec3> sourceBindT(static_cast<std::size_t>(sourceBoneCount));
		std::vector<glm::quat> sourceBindR(static_cast<std::size_t>(sourceBoneCount));
		std::vector<glm::vec3> sourceBindS(static_cast<std::size_t>(sourceBoneCount));
		std::vector<glm::quat> sourcePreR(static_cast<std::size_t>(sourceBoneCount));
		std::vector<glm::mat4> sourceBindWorld(static_cast<std::size_t>(sourceBoneCount), glm::mat4(1.0f));
		std::vector<glm::quat> sourceBindWorldRot(static_cast<std::size_t>(sourceBoneCount));
		std::vector<glm::vec3> targetBindT(static_cast<std::size_t>(targetBoneCount));
		std::vector<glm::quat> targetBindR(static_cast<std::size_t>(targetBoneCount));
		std::vector<glm::vec3> targetBindS(static_cast<std::size_t>(targetBoneCount));
		std::vector<glm::quat> targetPreR(static_cast<std::size_t>(targetBoneCount));
		std::vector<glm::mat4> targetBindWorld(static_cast<std::size_t>(targetBoneCount), glm::mat4(1.0f));
		std::vector<glm::quat> targetBindWorldRot(static_cast<std::size_t>(targetBoneCount));

		const auto bindGet = [&](const SkeletonAsset& skeleton, const std::vector<int>& order,
			std::vector<glm::vec3>& bindT, std::vector<glm::quat>& bindR,
			std::vector<glm::vec3>& bindS, std::vector<glm::quat>& preR,
			std::vector<glm::mat4>& bindWorld, std::vector<glm::quat>& bindWorldRot) {
			for (const int index : order)
			{
				const SkeletonJoint& joint = skeleton.joints[static_cast<std::size_t>(index)];
				const glm::mat4 pre = joint.localOffset * (joint.parent < 0 ? joint.rootBind : glm::mat4(1.0f));
				preR[static_cast<std::size_t>(index)] = MatrixRotationGet(pre);
				DecomposeOrDefault(joint.localBind,
					bindT[static_cast<std::size_t>(index)], bindR[static_cast<std::size_t>(index)],
					bindS[static_cast<std::size_t>(index)]);
				const glm::mat4 local = pre *
					glm::translate(glm::mat4(1.0f), bindT[static_cast<std::size_t>(index)]) *
					glm::mat4_cast(bindR[static_cast<std::size_t>(index)]) *
					glm::scale(glm::mat4(1.0f), bindS[static_cast<std::size_t>(index)]);
				const bool hasParent = joint.parent >= 0 && joint.parent < static_cast<int>(order.size());
				bindWorld[static_cast<std::size_t>(index)] = hasParent
					? bindWorld[static_cast<std::size_t>(joint.parent)] * local : local;
				const glm::quat parentRot = hasParent ? bindWorldRot[static_cast<std::size_t>(joint.parent)]
					: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				bindWorldRot[static_cast<std::size_t>(index)] = glm::normalize(parentRot *
					preR[static_cast<std::size_t>(index)] * bindR[static_cast<std::size_t>(index)]);
			}
		};
		bindGet(sourceSkeleton, sourceOrder, sourceBindT, sourceBindR, sourceBindS, sourcePreR,
			sourceBindWorld, sourceBindWorldRot);
		bindGet(targetSkeleton, targetOrder, targetBindT, targetBindR, targetBindS, targetPreR,
			targetBindWorld, targetBindWorldRot);

		float translationScale = options.RootTranslationScale > 0.0f ? options.RootTranslationScale : 1.0f;
		if (options.RootTranslationScale <= 0.0f)
		{
			const int sourceHips = sourceSkeleton.humanoid.hips;
			const int targetHips = targetSkeleton.humanoid.hips;
			const int sourceHead = sourceSkeleton.humanoid.head;
			const int targetHead = targetSkeleton.humanoid.head;
			if (sourceHips >= 0 && sourceHips < sourceBoneCount &&
				targetHips >= 0 && targetHips < targetBoneCount)
			{
				float sourceHeight = glm::length(glm::vec3(sourceBindWorld[static_cast<std::size_t>(sourceHips)][3]));
				float targetHeight = glm::length(glm::vec3(targetBindWorld[static_cast<std::size_t>(targetHips)][3]));
				if (sourceHead >= 0 && sourceHead < sourceBoneCount && targetHead >= 0 && targetHead < targetBoneCount)
				{
					const float headSource = glm::length(glm::vec3(
						sourceBindWorld[static_cast<std::size_t>(sourceHead)][3] -
						sourceBindWorld[static_cast<std::size_t>(sourceHips)][3]));
					const float headTarget = glm::length(glm::vec3(
						targetBindWorld[static_cast<std::size_t>(targetHead)][3] -
						targetBindWorld[static_cast<std::size_t>(targetHips)][3]));
					if (headSource > 0.01f && headTarget > 0.01f)
					{
						sourceHeight = headSource;
						targetHeight = headTarget;
					}
				}
				if (sourceHeight > 0.01f && targetHeight > 0.01f)
					translationScale = targetHeight / sourceHeight;
			}
		}

		bool sourceHasScale = false;
		for (const AnimationChannel& channel : sourceClip.channels)
		{
			if (channel.path == AnimationPath::Scale && !channel.keyframes.empty())
			{
				sourceHasScale = true;
				break;
			}
		}
		std::vector<int> mappedTargets;
		mappedTargets.reserve(static_cast<std::size_t>(mappedRoles));
		for (int targetBone = 0; targetBone < targetBoneCount; ++targetBone)
		{
			if (targetToSource[static_cast<std::size_t>(targetBone)] < 0)
				continue;
			mappedTargets.push_back(targetBone);
			const SkeletonJoint& joint = targetSkeleton.joints[static_cast<std::size_t>(targetBone)];
			AnimationChannel translation;
			translation.nodeIndex = joint.nodeIndex;
			translation.path = AnimationPath::Translation;
			translation.interpolation = AnimationInterpolation::Linear;
			outClip.channels.push_back(std::move(translation));
			AnimationChannel rotation;
			rotation.nodeIndex = joint.nodeIndex;
			rotation.path = AnimationPath::Rotation;
			rotation.interpolation = AnimationInterpolation::Linear;
			outClip.channels.push_back(std::move(rotation));
			if (sourceHasScale)
			{
				AnimationChannel scale;
				scale.nodeIndex = joint.nodeIndex;
				scale.path = AnimationPath::Scale;
				scale.interpolation = AnimationInterpolation::Linear;
				outClip.channels.push_back(std::move(scale));
			}
		}
		const int channelsPerTarget = sourceHasScale ? 3 : 2;
		const float duration = (std::max)(0.0f, sourceClip.duration);
		const float sampleRate = glm::clamp(options.SampleRate > 0.0f ? options.SampleRate : 30.0f, 1.0f, 120.0f);
		const int intervals = duration > 0.0001f
			? (std::max)(1, static_cast<int>(std::ceil(duration * sampleRate))) : 0;
		const int keyCount = intervals + 1;
		for (int keyIndex = 0; keyIndex < keyCount; ++keyIndex)
		{
			const float time = intervals > 0 ? duration * static_cast<float>(keyIndex) /
				static_cast<float>(intervals) : 0.0f;
			PoseSample sourcePose;
			PoseClipSample(sourceSkeleton, &sourceClip, time, sourcePose);
			std::vector<glm::quat> sourceWorldRot(static_cast<std::size_t>(sourceBoneCount));
			for (const int index : sourceOrder)
			{
				const SkeletonJoint& joint = sourceSkeleton.joints[static_cast<std::size_t>(index)];
				const glm::quat parentRot = joint.parent >= 0 && joint.parent < sourceBoneCount
					? sourceWorldRot[static_cast<std::size_t>(joint.parent)]
					: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				sourceWorldRot[static_cast<std::size_t>(index)] = glm::normalize(parentRot *
					sourcePreR[static_cast<std::size_t>(index)] *
					sourcePose.rotations[static_cast<std::size_t>(index)]);
			}
			PoseSample targetPose;
			PoseBindGet(targetSkeleton, targetPose);
			std::vector<glm::quat> targetWorldRot(static_cast<std::size_t>(targetBoneCount));
			for (const int index : targetOrder)
			{
				const SkeletonJoint& joint = targetSkeleton.joints[static_cast<std::size_t>(index)];
				const glm::quat parentRot = joint.parent >= 0 && joint.parent < targetBoneCount
					? targetWorldRot[static_cast<std::size_t>(joint.parent)]
					: glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				const int sourceBone = targetToSource[static_cast<std::size_t>(index)];
				if (sourceBone >= 0)
				{
					const glm::quat delta = glm::normalize(
						sourceWorldRot[static_cast<std::size_t>(sourceBone)] *
						glm::inverse(sourceBindWorldRot[static_cast<std::size_t>(sourceBone)]));
					const glm::quat targetWorld = glm::normalize(
						delta * targetBindWorldRot[static_cast<std::size_t>(index)]);
					targetWorldRot[static_cast<std::size_t>(index)] = targetWorld;
					targetPose.rotations[static_cast<std::size_t>(index)] = glm::normalize(
						glm::inverse(parentRot * targetPreR[static_cast<std::size_t>(index)]) * targetWorld);
					const bool isHips = targetSkeleton.humanoid.hips == index;
					if (!isHips || options.RetargetRootTranslation)
					{
						const glm::vec3 deltaTranslation =
							sourcePose.translations[static_cast<std::size_t>(sourceBone)] -
							sourceBindT[static_cast<std::size_t>(sourceBone)];
						targetPose.translations[static_cast<std::size_t>(index)] =
							targetBindT[static_cast<std::size_t>(index)] + deltaTranslation * translationScale;
					}
					glm::vec3 scale = targetBindS[static_cast<std::size_t>(index)];
					for (int axis = 0; axis < 3; ++axis)
					{
						const float sourceBindAxis = sourceBindS[static_cast<std::size_t>(sourceBone)][axis];
						if (std::abs(sourceBindAxis) > 0.000001f)
							scale[axis] *= sourcePose.scales[static_cast<std::size_t>(sourceBone)][axis] / sourceBindAxis;
					}
					targetPose.scales[static_cast<std::size_t>(index)] = scale;
				}
				else
				{
					targetWorldRot[static_cast<std::size_t>(index)] = glm::normalize(parentRot *
						targetPreR[static_cast<std::size_t>(index)] *
						targetPose.rotations[static_cast<std::size_t>(index)]);
				}
			}
			for (int mappedIndex = 0; mappedIndex < static_cast<int>(mappedTargets.size()); ++mappedIndex)
			{
				const int targetBone = mappedTargets[static_cast<std::size_t>(mappedIndex)];
				const std::size_t channelBase = static_cast<std::size_t>(mappedIndex * channelsPerTarget);
				const glm::vec4 translationValue(
					targetPose.translations[static_cast<std::size_t>(targetBone)], 0.0f);
				const glm::vec4 rotationValue =
					Vec4FromQuat(targetPose.rotations[static_cast<std::size_t>(targetBone)]);
				outClip.channels[channelBase].keyframes.push_back(
					AnimationKeyframe{ time, translationValue, glm::vec4(0.0f), glm::vec4(0.0f) });
				outClip.channels[channelBase + 1].keyframes.push_back(
					AnimationKeyframe{ time, rotationValue, glm::vec4(0.0f), glm::vec4(0.0f) });
				if (sourceHasScale)
				{
					const glm::vec4 scaleValue(
						targetPose.scales[static_cast<std::size_t>(targetBone)], 0.0f);
					outClip.channels[channelBase + 2].keyframes.push_back(
						AnimationKeyframe{ time, scaleValue, glm::vec4(0.0f), glm::vec4(0.0f) });
				}
			}
		}
		if (outClip.channels.empty())
			return false;
		outClip.name = sourceClip.name.empty() ? "Retargeted Clip" :
			sourceClip.name + " (" + (targetSkeleton.name.empty() ? "Target" : targetSkeleton.name) + " Retarget)";
		outClip.duration = duration;
		outClip.generated = true;
		return true;
	}

	void EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outWorldMatrices)
	{
		std::vector<PoseLayerInput> layers;
		if (animation)
			layers.push_back({ animation, time, 1.0f, false });
		EvaluateJointWorldsLayered(skeleton, layers, boneOverrides, nullptr, false, nullptr, nullptr, outWorldMatrices);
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

	void EvaluateSkeletonJointWorldMatrices(
		const SkeletonAsset& skeleton,
		const AnimationComponent* animation,
		const ModelAsset* model,
		const AssetRegistry& assets,
		std::vector<glm::mat4>& outWorldMatrices,
		bool applyPhysicsOverrides)
	{
		thread_local std::vector<PoseLayerInput> layers;
		BuildPoseLayersFromComponent(skeleton, animation, model, assets, layers);
		EvaluateJointWorldsLayered(skeleton, layers,
			animation ? &animation->BoneOverrides : nullptr,
			animation ? &animation->PhysicsOverrides : nullptr,
			applyPhysicsOverrides,
			animation && !animation->IkWeights.empty() ? &animation->IkWeights : nullptr,
			animation && !animation->IkEnabled.empty() ? &animation->IkEnabled : nullptr,
			outWorldMatrices);
	}

	void EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationAsset* animation,
		float time,
		const std::vector<BoneTransformOverride>* boneOverrides,
		std::vector<glm::mat4>& outSkinMatrices)
	{
		thread_local std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(skeleton, animation, time, boneOverrides, jointWorlds);
		outSkinMatrices.resize(jointWorlds.size());
		for (std::size_t i = 0; i < jointWorlds.size() && i < skeleton.joints.size(); ++i)
		{
			outSkinMatrices[i] = skeleton.joints[i].control
				? glm::mat4(1.0f)
				: jointWorlds[i] * skeleton.joints[i].inverseBind;
		}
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

	void EvaluateSkeletonSkinMatrices(
		const SkeletonAsset& skeleton,
		const AnimationComponent* animation,
		const ModelAsset* model,
		const AssetRegistry& assets,
		std::vector<glm::mat4>& outSkinMatrices)
	{
		thread_local std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(skeleton, animation, model, assets, jointWorlds);
		outSkinMatrices.resize(jointWorlds.size());
		for (std::size_t i = 0; i < jointWorlds.size() && i < skeleton.joints.size(); ++i)
		{
			outSkinMatrices[i] = skeleton.joints[i].control
				? glm::mat4(1.0f)
				: jointWorlds[i] * skeleton.joints[i].inverseBind;
		}
	}

	void AnimationComponentAdvance(Scene& scene, const AssetRegistry& assets, float deltaTime)
	{
		Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId entity) {
			auto* animation = registry.TryGet<AnimationComponent>(entity);
			if (!animation || !animation->Playing)
				return;
			const auto* mesh = registry.TryGet<MeshComponent>(entity);
			const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
			animation->ActiveEvents.clear();
			animation->ActiveEventPayloads.clear();
			animation->ActiveEventRecords.clear();

			if (animation->States.empty())
			{
				if (animation->EventGraphEntered)
				{
					EventBindingsDispatch(*animation, AnimationEventSourceType::GraphExit, {}, -1);
					EventDispatchFinalize(*animation);
					animation->EventGraphEntered = false;
					animation->EventLastState.clear();
					animation->TransitionStartDispatched = false;
					animation->ActiveTransitionIndex = -1;
				}
				if (!model)
					return;
				const AssetId clipId = animation->Animation != INVALID_ASSET_ID
					? animation->Animation : model->primaryAnimationId;
				const AnimationAsset* clip = assets.AnimationTryGet(clipId);
				if (!clip || clip->duration <= 0.0f)
					return;
				const float previous = animation->Time;
				animation->Time += deltaTime * animation->Speed;
				if (animation->Loop)
				{
					animation->Time = std::fmod(animation->Time, clip->duration);
					if (animation->Time < 0.0f)
						animation->Time += clip->duration;
				}
				else
				{
					animation->Time = std::clamp(animation->Time, 0.0f, clip->duration);
				}
				(void)previous;
				return;
			}

			if (!StateFind(*animation, animation->CurrentState) && !animation->States.empty())
			{
				animation->CurrentState = animation->States.front().Name;
				animation->Time = 0.0f;
			}
			const AnimationState* current = StateFind(*animation, animation->CurrentState);
			if (!current)
				return;
			if (!animation->EventGraphEntered)
			{
				animation->EventGraphEntered = true;
				EventBindingsDispatch(*animation, AnimationEventSourceType::GraphEnter, {}, -1);
			}

			// Input bindings whose target is an animation parameter write the
			// parameter before transitions are evaluated (e.g. MoveSpeed control).
			if (model)
			{
				const SkeletonAsset* bindingSkeleton = assets.SkeletonTryGet(model->primarySkeletonId);
				if (bindingSkeleton)
				{
					const InputSystem& input = InputSystemGet();
					for (const SkeletonJoint& joint : bindingSkeleton->joints)
					{
						if (!joint.control)
							continue;
						for (const SkeletonControlBinding& binding : joint.controlBindings)
						{
							if (!binding.enabled || binding.target != SkeletonControlBindingTarget::AnimParameter ||
								binding.inputAction.empty() || binding.targetName.empty())
								continue;
							if (AnimationParameter* parameter = ParameterFind(*animation, binding.targetName))
								parameter->Value = input.ValueGet(binding.inputAction) * binding.scale;
						}
					}
				}
			}

			bool transitioning = !animation->PreviousState.empty() &&
				animation->TransitionDuration > 0.000001f &&
				animation->TransitionElapsed < animation->TransitionDuration;
			if (!transitioning && !animation->PendingState.empty())
			{
				const std::string target = animation->PendingState;
				animation->PendingState.clear();
				if (StateFind(*animation, target) && target != animation->CurrentState)
				{
					animation->PreviousState = animation->CurrentState;
					animation->PreviousTime = animation->Time;
					animation->CurrentState = target;
					animation->Time = 0.0f;
					animation->TransitionDuration = 0.25f;
					animation->TransitionElapsed = 0.0f;
					animation->TransitionEasing = AnimationTransitionEasing::Linear;
					animation->ActiveTransitionIndex = -1;
					animation->TransitionStartDispatched = false;
					current = StateFind(*animation, animation->CurrentState);
					transitioning = false;
				}
			}
			for (std::size_t transitionIndex = 0; transitionIndex < animation->Transitions.size(); ++transitionIndex)
			{
				const AnimationTransition& transition = animation->Transitions[transitionIndex];
				if (transitioning)
				{
					const bool allow = transition.Interrupt == AnimationTransitionInterrupt::Both ||
						(transition.Interrupt == AnimationTransitionInterrupt::Destination &&
							transition.FromState == animation->CurrentState) ||
						(transition.Interrupt == AnimationTransitionInterrupt::Source &&
							transition.FromState == animation->PreviousState);
					if (!allow)
						continue;
				}
				else if (!transition.FromState.empty() && transition.FromState != animation->CurrentState)
				{
					continue;
				}
				if (transition.ToState.empty() || !StateFind(*animation, transition.ToState))
					continue;
				if (transition.ToState == animation->CurrentState)
					continue;
				if (!TransitionConditionMet(transition, *animation))
					continue;
				if (!TransitionExitTimeMet(transition, *current, animation->Time, assets, model))
					continue;
				animation->PreviousState = animation->CurrentState;
				animation->PreviousTime = animation->Time;
				animation->TransitionDuration = (std::max)(0.0f, transition.Duration);
				animation->TransitionElapsed = 0.0f;
				animation->TransitionEasing = transition.Easing;
				animation->ActiveTransitionIndex = static_cast<int>(transitionIndex);
				animation->TransitionStartDispatched = false;
				const std::string targetName = transition.ToState;
				animation->CurrentState = targetName;
				const AnimationState* targetState = StateFind(*animation, targetName);
				const float targetDuration = targetState ? StateClipDurationGet(assets, model, *targetState) : 0.0f;
				float offset = transition.Offset;
				if (offset > 0.0f && offset < 1.0f)
					offset *= targetDuration;
				animation->Time = targetDuration > 0.0f ? glm::clamp(offset, 0.0f, targetDuration) : (std::max)(0.0f, offset);
				TransitionConsumeTriggers(transition, *animation);
				current = StateFind(*animation, animation->CurrentState);
				if (animation->TransitionDuration <= 0.000001f)
				{
					EventBindingsDispatch(*animation, AnimationEventSourceType::TransitionStart, {}, static_cast<int>(transitionIndex));
					EventBindingsDispatch(*animation, AnimationEventSourceType::TransitionEnd, {}, static_cast<int>(transitionIndex));
					animation->TransitionStartDispatched = false;
					animation->ActiveTransitionIndex = -1;
				}
				break;
			}

			if (!current)
				return;

			const bool crossfadeActiveBefore = !animation->PreviousState.empty() &&
				animation->TransitionDuration > 0.000001f &&
				animation->TransitionElapsed < animation->TransitionDuration;
			if (crossfadeActiveBefore && !animation->TransitionStartDispatched)
			{
				EventBindingsDispatch(*animation, AnimationEventSourceType::TransitionStart, {},
					animation->ActiveTransitionIndex);
				animation->TransitionStartDispatched = true;
			}
			if (animation->TransitionDuration > 0.000001f && !animation->PreviousState.empty())
			{
				animation->TransitionElapsed = (std::min)(animation->TransitionElapsed + deltaTime, animation->TransitionDuration);
				if (animation->TransitionElapsed >= animation->TransitionDuration)
					animation->PreviousState.clear();
			}
			{
				const bool crossfadeActiveAfter = !animation->PreviousState.empty() &&
					animation->TransitionDuration > 0.000001f &&
					animation->TransitionElapsed < animation->TransitionDuration;
				if (!crossfadeActiveAfter && animation->TransitionStartDispatched)
				{
					EventBindingsDispatch(*animation, AnimationEventSourceType::TransitionEnd, {},
						animation->ActiveTransitionIndex);
					animation->TransitionStartDispatched = false;
					animation->ActiveTransitionIndex = -1;
				}
			}
			if (const AnimationState* previous = StateFind(*animation, animation->PreviousState))
			{
				const float previousDuration = StateClipDurationGet(assets, model, *previous);
				SampleTimeAdvance(*previous, previousDuration, deltaTime, true, animation->PreviousTime,
					StatePlaybackSpeedGet(*animation, *previous));
			}

			const float clipDuration = StateClipDurationGet(assets, model, *current);
			const float previousTime = animation->Time;
			if (!current->BindPose)
				SampleTimeAdvance(*current, clipDuration, deltaTime, true, animation->Time,
					StatePlaybackSpeedGet(*animation, *current));
			if (animation->EventLastState != current->Name)
			{
				if (!animation->EventLastState.empty())
					EventBindingsDispatch(*animation, AnimationEventSourceType::StateExit,
						animation->EventLastState, -1);
				EventBindingsDispatch(*animation, AnimationEventSourceType::StateEnter, current->Name, -1);
				animation->EventLastState = current->Name;
			}
			const bool timeLooped = current->Loop && clipDuration > 0.0f;
			EventsCollect(*animation, *current, previousTime, animation->Time, timeLooped);
			EventTimeBindingsCollect(*animation, *current, previousTime, animation->Time, timeLooped);
			EventDispatchFinalize(*animation);

			if ((current->RootMotion || current->RootMotionMode != AnimationRootMotionMode::None) && model)
			{
				const AssetId clipId = current->Clip != INVALID_ASSET_ID ? current->Clip : model->primaryAnimationId;
				const AnimationAsset* clip = assets.AnimationTryGet(clipId);
				const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
				if (clip && meshComponent)
				{
					const SkeletonAsset* skeleton = assets.SkeletonTryGet(model->primarySkeletonId);
					if (!skeleton || skeleton->joints.empty())
						return;
					int rootIndex = 0;
					while (rootIndex < static_cast<int>(skeleton->joints.size()) &&
						skeleton->joints[static_cast<std::size_t>(rootIndex)].parent >= 0)
					{
						++rootIndex;
					}
					std::vector<glm::mat4> previousWorlds;
					std::vector<glm::mat4> currentWorlds;
					EvaluateSkeletonJointWorldMatrices(*skeleton, clip, previousTime, nullptr, previousWorlds);
					EvaluateSkeletonJointWorldMatrices(*skeleton, clip, animation->Time, nullptr, currentWorlds);
					if (rootIndex < static_cast<int>(previousWorlds.size()) &&
						rootIndex < static_cast<int>(currentWorlds.size()))
					{
						const glm::mat4 delta = currentWorlds[static_cast<std::size_t>(rootIndex)] *
							glm::inverse(previousWorlds[static_cast<std::size_t>(rootIndex)]);
						glm::vec3 deltaPosition(delta[3]);
						const TransformDecomposition deltaDecomposition = TransformDecomposeGet(delta);
						const glm::vec3 deltaForward = deltaDecomposition.Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
						float yawDelta = std::atan2(-deltaForward.x, -deltaForward.z);
						AnimationRootMotionMode mode = current->RootMotionMode;
						if (mode == AnimationRootMotionMode::None && current->RootMotion)
							mode = AnimationRootMotionMode::Horizontal;
						if (mode == AnimationRootMotionMode::None)
							return;
						if (mode == AnimationRootMotionMode::Horizontal)
						{
							deltaPosition.y = 0.0f;
							yawDelta = 0.0f;
						}
						else if (mode == AnimationRootMotionMode::Vertical)
						{
							deltaPosition.x = 0.0f;
							deltaPosition.z = 0.0f;
							yawDelta = 0.0f;
						}
						else if (mode == AnimationRootMotionMode::RotationOnly)
						{
							deltaPosition = glm::vec3(0.0f);
						}
						if (current->RootMotionLockRotation)
							yawDelta = 0.0f;
						if (std::abs(deltaPosition.x) + std::abs(deltaPosition.y) + std::abs(deltaPosition.z) +
							std::abs(yawDelta) < 0.0000001f)
							return;
						if (registry.TryGet<CharacterControllerComponent>(entity))
						{
							animation->PendingRootMotion += deltaPosition;
							animation->PendingRootYawDegrees += glm::degrees(yawDelta);
							animation->HasPendingRootMotion = true;
						}
						else
						{
							const glm::mat4 rootDelta = glm::translate(glm::mat4(1.0f), deltaPosition) *
								glm::rotate(glm::mat4(1.0f), yawDelta, glm::vec3(0.0f, 1.0f, 0.0f));
							glm::mat4 world = EntityWorldTransformGet(scene, entity);
							const glm::mat4 movedWorld = world * rootDelta;
							glm::mat4 localWorld = movedWorld;
							if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
								hierarchy && hierarchy->Parent != InvalidEntityId)
							{
								localWorld = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * movedWorld;
							}
							if (auto* transform = registry.TryGet<TransformComponent>(entity))
							{
								const TransformDecomposition decomposition = TransformDecomposeGet(localWorld);
								transform->Position = glm::vec3(decomposition.Position);
								transform->Rotation = TransformRotationDegreesGet(decomposition.Rotation);
								transform->Scale = decomposition.Scale;
							}
						}
					}
				}
			}
		});
	}

	bool AnimationParameterSet(AnimationComponent& animation, const std::string& name, float value)
	{
		AnimationParameter* parameter = ParameterFind(animation, name);
		if (!parameter)
			return false;
		parameter->Value = parameter->Type == AnimationParameterType::Trigger ? (value != 0.0f ? 1.0f : 0.0f) : value;
		return true;
	}

	bool AnimationStateRequest(AnimationComponent& animation, const std::string& state, float duration)
	{
		if (!StateFind(animation, state))
			return false;
		if (animation.CurrentState.empty())
		{
			animation.CurrentState = state;
			animation.Time = 0.0f;
			return true;
		}
		if (animation.CurrentState == state)
			return true;
		animation.PreviousState = animation.CurrentState;
		animation.PreviousTime = animation.Time;
		animation.CurrentState = state;
		animation.Time = 0.0f;
		animation.TransitionDuration = (std::max)(0.0f, duration >= 0.0f ? duration : 0.25f);
		animation.TransitionElapsed = 0.0f;
		animation.ActiveTransitionIndex = -1;
		animation.TransitionStartDispatched = false;
		return true;
	}

	bool AnimationTriggerFire(AnimationComponent& animation, const std::string& name)
	{
		AnimationParameter* parameter = ParameterFind(animation, name);
		if (!parameter)
			return false;
		parameter->Value = 1.0f;
		return true;
	}

	bool AnimationEventConsume(AnimationComponent& animation, std::string& eventName)
	{
		std::string payload;
		return AnimationEventConsumeData(animation, eventName, payload);
	}

	bool AnimationEventConsumeData(AnimationComponent& animation, std::string& eventName,
		std::string& payload)
	{
		AnimationEventRecord record;
		if (!AnimationEventConsumeRecord(animation, record))
			return false;
		eventName = record.Name;
		payload = record.Payload;
		return true;
	}

	bool AnimationEventConsumeRecord(AnimationComponent& animation, AnimationEventRecord& out)
	{
		if (!animation.ActiveEventRecords.empty())
		{
			out = animation.ActiveEventRecords.front();
			animation.ActiveEventRecords.erase(animation.ActiveEventRecords.begin());
			if (!animation.ActiveEvents.empty())
				animation.ActiveEvents.erase(animation.ActiveEvents.begin());
			if (!animation.ActiveEventPayloads.empty())
				animation.ActiveEventPayloads.erase(animation.ActiveEventPayloads.begin());
			for (auto it = animation.EventTrace.rbegin(); it != animation.EventTrace.rend(); ++it)
			{
				if (it->Sequence == out.Sequence)
				{
					it->Consumed = true;
					break;
				}
			}
			out.Consumed = true;
			return true;
		}
		if (animation.ActiveEvents.empty())
			return false;
		out = AnimationEventRecord{};
		out.Name = animation.ActiveEvents.front();
		out.Payload = animation.ActiveEventPayloads.empty() ? std::string() : animation.ActiveEventPayloads.front();
		out.Priority = 0;
		out.Source = AnimationEventSourceType::Manual;
		out.Consumed = true;
		animation.ActiveEvents.erase(animation.ActiveEvents.begin());
		if (!animation.ActiveEventPayloads.empty())
			animation.ActiveEventPayloads.erase(animation.ActiveEventPayloads.begin());
		return true;
	}

	bool AnimationEventEmit(AnimationComponent& animation, const std::string& eventName,
		const std::string& payload)
	{
		if (eventName.empty())
			return false;
		AnimationEventRecord record;
		if (const AnimationEventDefinition* definition = EventDefinitionFind(animation, eventName))
		{
			if (!definition->Enabled)
				return false;
			record.Name = definition->Name;
			record.PayloadType = definition->PayloadType;
			record.Payload = payload.empty() ? definition->DefaultPayload : payload;
			record.Priority = definition->Priority;
		}
		else
		{
			record.Name = eventName;
			record.Payload = payload;
			record.PayloadType = AnimationEventPayloadType::String;
			record.Priority = 0;
		}
		record.Source = AnimationEventSourceType::Manual;
		EventRecordEnqueue(animation, record, "Manual");
		EventDispatchFinalize(animation);
		return true;
	}

	bool AnimationEventPayloadValidate(AnimationEventPayloadType type, const std::string& payload,
		std::string* outIssue)
	{
		return EventPayloadValidateInternal(type, payload, outIssue);
	}

	bool AnimationEventGraphValidate(const AnimationComponent& animation,
		std::vector<std::string>& outIssues)
	{
		EventGraphValidateInternal(animation, outIssues);
		return outIssues.empty();
	}

	bool SkeletonSocketWorldMatrixGet(const SkeletonAsset& skeleton,
		const std::vector<glm::mat4>& jointWorlds,
		const std::string& socketName,
		glm::mat4& outWorld)
	{
		for (const SkeletonSocket& socket : skeleton.sockets)
		{
			if (socket.name != socketName || socket.boneIndex < 0 ||
				socket.boneIndex >= static_cast<int>(jointWorlds.size()))
			{
				continue;
			}
			outWorld = jointWorlds[static_cast<std::size_t>(socket.boneIndex)] * socket.localTransform;
			return true;
		}
		return false;
	}

	bool SkeletonBoneIndexFind(const SkeletonAsset& skeleton, const std::string& name, int& outIndex)
	{
		for (int index = 0; index < static_cast<int>(skeleton.joints.size()); ++index)
		{
			if (skeleton.joints[static_cast<std::size_t>(index)].name == name)
			{
				outIndex = index;
				return true;
			}
		}
		return false;
	}
}
