#include "CharacterRuntime.h"
#include "ECS/Components.h"
#include "ECS/Resource/Scene.h"
#include "ECS/TransformUtils.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetTypes.h"
#include "Animation/AnimationSampler.h"
#include "Animation/RigRuntime.h"
#include "Physics/PhysicsWorld.h"
#include "Input/InputSystem.h"
#include "log/log.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <sstream>

namespace Rune
{
	namespace
	{
		std::string LowerCopy(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		bool ContainsAny(const std::string& value, std::initializer_list<const char*> needles)
		{
			for (const char* needle : needles)
			{
				if (value.find(needle) != std::string::npos)
					return true;
			}
			return false;
		}

		bool NameIsLeft(const std::string& lower)
		{
			if (lower.find("right") != std::string::npos || lower.find("_r_") != std::string::npos ||
				lower.find(".r") != std::string::npos || lower.find(" r_") != std::string::npos)
				return false;
			return lower.find("left") != std::string::npos || lower.find("_l_") != std::string::npos ||
				lower.find(".l") != std::string::npos || lower.find(" l_") != std::string::npos ||
				lower.find("l_") == 0 || lower.find("l.") == 0;
		}

		bool NameIsRight(const std::string& lower)
		{
			if (lower.find("left") != std::string::npos || lower.find("_l_") != std::string::npos ||
				lower.find(".l") != std::string::npos || lower.find(" l_") != std::string::npos)
				return false;
			return lower.find("right") != std::string::npos || lower.find("_r_") != std::string::npos ||
				lower.find(".r") != std::string::npos || lower.find(" r_") != std::string::npos ||
				lower.find("r_") == 0 || lower.find("r.") == 0;
		}

		float EntityWorldYawGet(const Scene& scene, EntityId entity)
		{
			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const TransformDecomposition decomposition = TransformDecomposeGet(world);
			const glm::vec3 forward = decomposition.Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
			return std::atan2(-forward.x, -forward.z);
		}

		float ShortestAngleDelta(float fromRadians, float toRadians);

		float CameraYawGet(const Scene& scene, EntityId entity, const float* overrideYawRadians,
			float fallbackYawRadians)
		{
			if (overrideYawRadians)
				return *overrideYawRadians;
			const Registry& registry = scene.RegistryGet();
			float yaw = 0.0f;
			bool found = false;
			registry.EachEntity([&](EntityId candidate) {
				if (found)
					return;
				const auto* follow = registry.TryGet<FollowCameraComponent>(candidate);
				if (follow && follow->Enabled && follow->Target == entity)
				{
					yaw = follow->Yaw;
					found = true;
				}
			});
			// FollowCameraComponent stores Yaw in degrees for UI/persistence;
			// the character movement/facing basis works in radians.
			return found ? glm::radians(yaw) : fallbackYawRadians;
		}

		// Applies a world-Y yaw delta to the current orientation instead of
		// rebuilding rotation from Euler angles. This preserves model base
		// orientation and keeps parented characters from flipping axes.
		void EntityWorldYawSet(Scene& scene, EntityId entity, float yawRadians)
		{
			Registry& registry = scene.RegistryGet();
			auto* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return;
			const float currentYaw = EntityWorldYawGet(scene, entity);
			const float delta = ShortestAngleDelta(currentYaw, yawRadians);
			if (std::abs(delta) < 0.000001f)
				return;
			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const TransformDecomposition decomposition = TransformDecomposeGet(world);
			const glm::quat newWorldRotation =
				glm::angleAxis(delta, glm::vec3(0.0f, 1.0f, 0.0f)) * decomposition.Rotation;
			glm::quat localRotation = newWorldRotation;
			if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
				hierarchy && hierarchy->Parent != InvalidEntityId)
			{
				const TransformDecomposition parent =
					TransformDecomposeGet(EntityWorldTransformGet(scene, hierarchy->Parent));
				localRotation = glm::inverse(parent.Rotation) * newWorldRotation;
			}
			transform->Rotation = TransformRotationDegreesGet(localRotation);
		}

		float Approach(float current, float target, float maxDelta)
		{
			if (current < target)
				return (std::min)(current + maxDelta, target);
			return (std::max)(current - maxDelta, target);
		}

		glm::vec2 Approach2D(glm::vec2 current, glm::vec2 target, float maxDelta)
		{
			const glm::vec2 delta = target - current;
			const float length = glm::length(delta);
			if (length <= maxDelta || length < 0.000001f)
				return target;
			return current + delta / length * maxDelta;
		}

		float ShortestAngleDelta(float fromRadians, float toRadians)
		{
			constexpr float twoPi = 6.28318530718f;
			float delta = std::fmod(toRadians - fromRadians + 3.14159265359f, twoPi) - 3.14159265359f;
			if (delta < -3.14159265359f)
				delta += twoPi;
			return delta;
		}

		float ModelForwardOffsetRadiansGet(const CharacterControllerComponent& component)
		{
			return component.ModelForwardOffsetAssigned
				? glm::radians(component.ModelForwardYawOffsetDegrees) : 0.0f;
		}

		float CharacterVisualYawGet(const Scene& scene, EntityId entity,
			const CharacterControllerComponent& component)
		{
			return EntityWorldYawGet(scene, entity) + ModelForwardOffsetRadiansGet(component);
		}

		void CharacterVisualYawSet(Scene& scene, EntityId entity,
			const CharacterControllerComponent& component, float visualYawRadians)
		{
			EntityWorldYawSet(scene, entity, visualYawRadians - ModelForwardOffsetRadiansGet(component));
		}

		// Detects which way a character model faces in local space. Our heading
		// convention uses -Z as yaw 0; glTF characters commonly face +Z. Mesh
		// bounds are more reliable than the bind skeleton, whose exported rest
		// stance can be twisted relative to the actual mesh.
		bool DetectCharacterModelForwardOffset(Scene& scene, const AssetRegistry& assets,
			EntityId entity, CharacterControllerComponent& component)
		{
			if (component.ModelForwardOffsetAssigned)
				return false;
			const Registry& registry = scene.RegistryGet();
			const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
			const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
			if (!model)
				return false;

			glm::vec3 boundsMin(1e9f);
			glm::vec3 boundsMax(-1e9f);
			bool hasBounds = false;
			for (const ModelMesh& modelMesh : model->meshes)
			{
				const MeshAsset* mesh = assets.MeshTryGet(modelMesh.Mesh);
				if (!mesh || !mesh->hasBounds)
					continue;
				for (int corner = 0; corner < 8; ++corner)
				{
					const glm::vec3 point(
						(corner & 1) ? mesh->boundsMax.x : mesh->boundsMin.x,
						(corner & 2) ? mesh->boundsMax.y : mesh->boundsMin.y,
						(corner & 4) ? mesh->boundsMax.z : mesh->boundsMin.z);
					const glm::vec3 worldPoint(modelMesh.LocalTransform * glm::vec4(point, 1.0f));
					boundsMin = glm::min(boundsMin, worldPoint);
					boundsMax = glm::max(boundsMax, worldPoint);
				}
				hasBounds = true;
			}
			glm::vec3 forward(0.0f);
			if (hasBounds)
			{
				const glm::vec3 extent = boundsMax - boundsMin;
				if (extent.x >= extent.z)
					forward = glm::vec3(0.0f, 0.0f, (boundsMax.z + boundsMin.z) >= 0.0f ? 1.0f : -1.0f);
				else
					forward = glm::vec3((boundsMax.x + boundsMin.x) >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
			}
			else if (!model->skeletonIds.empty())
			{
				// Fallback for meshes without bounds: use shoulder/leg separation
				// in the bind pose.
				const int slot = glm::clamp(component.SkeletonSlot, 0,
					static_cast<int>(model->skeletonIds.size()) - 1);
				const SkeletonAsset* skeleton =
					assets.SkeletonTryGet(model->skeletonIds[static_cast<std::size_t>(slot)]);
				if (!skeleton)
					return false;
				std::vector<glm::mat4> bind;
				EvaluateSkeletonJointWorldMatrices(*skeleton, nullptr, 0.0f, nullptr, bind);
				const SkeletonHumanoidProfile& humanoid = skeleton->humanoid;
				const auto valid = [&](int index) {
					return index >= 0 && index < static_cast<int>(bind.size());
				};
				glm::vec3 left(0.0f);
				glm::vec3 right(0.0f);
				bool hasSide = false;
				const auto usePair = [&](int leftBone, int rightBone) {
					if (hasSide || !valid(leftBone) || !valid(rightBone))
						return;
					left = glm::vec3(bind[static_cast<std::size_t>(leftBone)][3]);
					right = glm::vec3(bind[static_cast<std::size_t>(rightBone)][3]);
					hasSide = true;
				};
				usePair(humanoid.leftShoulder, humanoid.rightShoulder);
				usePair(humanoid.leftUpperArm, humanoid.rightUpperArm);
				usePair(humanoid.leftUpperLeg, humanoid.rightUpperLeg);
				usePair(humanoid.leftFoot, humanoid.rightFoot);
				if (!hasSide)
					return false;
				glm::vec3 leftAxis = left - right;
				leftAxis.y = 0.0f;
				if (glm::length(leftAxis) < 0.001f)
					return false;
				forward = glm::cross(glm::normalize(leftAxis), glm::vec3(0.0f, 1.0f, 0.0f));
			}
			if (glm::length(forward) < 0.001f)
				return false;
			forward = glm::normalize(forward);
			component.ModelForwardYawOffsetDegrees = glm::degrees(std::atan2(-forward.x, -forward.z));
			component.ModelForwardOffsetAssigned = true;

			// Old scenes initialized the follow camera from the entity's raw yaw.
			// If it still matches that pre-offset value, rotate it behind the
			// model's actual visual forward once.
			float followYaw = 0.0f;
			bool hasFollow = false;
			registry.EachEntity([&](EntityId candidate) {
				if (hasFollow)
					return;
				const auto* follow = registry.TryGet<FollowCameraComponent>(candidate);
				if (follow && follow->Target == entity)
				{
					followYaw = follow->Yaw;
					hasFollow = true;
				}
			});
			const float rawYawDegrees = glm::degrees(EntityWorldYawGet(scene, entity));
			if (hasFollow && std::abs(ShortestAngleDelta(glm::radians(followYaw),
				glm::radians(rawYawDegrees))) < 0.02f)
			{
				Registry& mutableRegistry = scene.RegistryGet();
				mutableRegistry.EachEntity([&](EntityId candidate) {
					if (auto* follow = mutableRegistry.TryGet<FollowCameraComponent>(candidate);
						follow && follow->Target == entity)
						follow->Yaw += component.ModelForwardYawOffsetDegrees;
				});
			}
			return true;
		}

		void SetEntityWorldPositionRotation(Scene& scene, EntityId entity, const glm::vec3& position,
			const glm::quat& rotation)
		{
			Registry& registry = scene.RegistryGet();
			auto* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return;
			glm::mat4 world = glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation);
			if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
				hierarchy && hierarchy->Parent != InvalidEntityId)
			{
				world = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * world;
			}
			const TransformDecomposition decomposition = TransformDecomposeGet(world);
			transform->Position = decomposition.Position;
			transform->Rotation = TransformRotationDegreesGet(decomposition.Rotation);
		}

		void EnsureAnimationParameter(AnimationComponent& animation, const std::string& name,
			AnimationParameterType type, float defaultValue = 0.0f)
		{
			for (AnimationParameter& parameter : animation.Parameters)
			{
				if (parameter.Name == name)
					return;
			}
			AnimationParameter parameter;
			parameter.Name = name;
			parameter.Type = type;
			parameter.Value = defaultValue;
			parameter.DefaultValue = defaultValue;
			animation.Parameters.push_back(std::move(parameter));
		}

		int FindClipByName(const AssetRegistry& assets, const ModelAsset& model,
			std::initializer_list<const char*> needles)
		{
			int fallback = -1;
			for (const AssetId clipId : model.animationIds)
			{
				const AnimationAsset* clip = assets.AnimationTryGet(clipId);
				if (!clip)
					continue;
				const std::string lower = LowerCopy(clip->name);
				for (const char* needle : needles)
				{
					if (lower.find(needle) != std::string::npos)
						return static_cast<int>(clipId);
				}
			}
			return fallback;
		}

		void AddTransition(AnimationComponent& animation, const std::string& from, const std::string& to,
			const std::string& parameter, AnimationTransitionCompare compare, float threshold, float duration)
		{
			AnimationTransition transition;
			transition.FromState = from;
			transition.ToState = to;
			transition.Parameter = parameter;
			transition.Compare = compare;
			transition.Threshold = threshold;
			transition.Duration = duration;
			animation.Transitions.push_back(std::move(transition));
		}

		bool StateExists(const AnimationComponent& animation, const std::string& name)
		{
			for (const AnimationState& state : animation.States)
			{
				if (state.Name == name)
					return true;
			}
			return false;
		}

		void AddState(AnimationComponent& animation, const AssetRegistry& assets, const std::string& name,
			AssetId clipId, float graphX, float graphY, bool loop = true)
		{
			if (clipId == INVALID_ASSET_ID || StateExists(animation, name))
				return;
			AnimationState state;
			state.Name = name;
			state.Clip = clipId;
			state.Loop = loop;
			state.GraphX = graphX;
			state.GraphY = graphY;
			animation.States.push_back(std::move(state));
		}

		bool FindRole(std::string& lower, const SkeletonAsset& skeleton, int& outIndex,
			std::initializer_list<const char*> roles, int side)
		{
			for (int index = 0; index < static_cast<int>(skeleton.joints.size()); ++index)
			{
				lower = LowerCopy(skeleton.joints[static_cast<std::size_t>(index)].name);
				bool sideOk = true;
				if (side > 0)
					sideOk = NameIsLeft(lower);
				else if (side < 0)
					sideOk = NameIsRight(lower);
				if (!sideOk)
					continue;
				for (const char* role : roles)
				{
					if (lower.find(role) != std::string::npos)
					{
						outIndex = index;
						return true;
					}
				}
			}
			return false;
		}
	}

	void SkeletonHumanoidAutoDetect(SkeletonAsset& skeleton)
	{
		SkeletonHumanoidProfile profile;
		std::string lower;
		int index = -1;
		// Core chain.
		if (FindRole(lower, skeleton, index, { "hips", "pelvis" }, 0)) profile.hips = index;
		if (FindRole(lower, skeleton, index, { "spine2", "spine_02", "upperchest", "chest" }, 0)) profile.chest = index;
		if (FindRole(lower, skeleton, index, { "spine1", "spine_01", "spine" }, 0)) profile.spine = index;
		if (profile.spine == profile.chest)
		{
			profile.spine = -1;
			for (int i = 0; i < static_cast<int>(skeleton.joints.size()); ++i)
			{
				if (i == profile.chest)
					continue;
				const std::string candidate = LowerCopy(skeleton.joints[static_cast<std::size_t>(i)].name);
				if (candidate.find("spine") != std::string::npos ||
					candidate.find("torso") != std::string::npos ||
					candidate.find("chest") != std::string::npos)
				{
					profile.spine = i;
					break;
				}
			}
		}
		if (FindRole(lower, skeleton, index, { "neck" }, 0)) profile.neck = index;
		if (FindRole(lower, skeleton, index, { "head" }, 0)) profile.head = index;
		// Arms.
		if (FindRole(lower, skeleton, index, { "leftshoulder", "left_shoulder", "l_clavicle", "clavicle_l" }, 1)) profile.leftShoulder = index;
		if (FindRole(lower, skeleton, index, { "leftupperarm", "left_upperarm", "upperarm_l", "l_upperarm", "leftarm", "left_arm", "arm_l", "l_arm" }, 1)) profile.leftUpperArm = index;
		if (FindRole(lower, skeleton, index, { "leftlowerarm", "left_lowerarm", "leftforearm", "forearm_l", "l_forearm" }, 1)) profile.leftLowerArm = index;
		if (FindRole(lower, skeleton, index, { "lefthand", "left_hand", "hand_l", "l_hand" }, 1)) profile.leftHand = index;
		if (FindRole(lower, skeleton, index, { "rightshoulder", "right_shoulder", "r_clavicle", "clavicle_r" }, -1)) profile.rightShoulder = index;
		if (FindRole(lower, skeleton, index, { "rightupperarm", "right_upperarm", "upperarm_r", "r_upperarm", "rightarm", "right_arm", "arm_r", "r_arm" }, -1)) profile.rightUpperArm = index;
		if (FindRole(lower, skeleton, index, { "rightlowerarm", "right_lowerarm", "rightforearm", "forearm_r", "r_forearm" }, -1)) profile.rightLowerArm = index;
		if (FindRole(lower, skeleton, index, { "righthand", "right_hand", "hand_r", "r_hand" }, -1)) profile.rightHand = index;
		// Legs.
		if (FindRole(lower, skeleton, index, { "leftupperleg", "left_upperleg", "leftupleg", "left_upLeg", "leftthigh", "thigh_l", "l_thigh" }, 1)) profile.leftUpperLeg = index;
		if (FindRole(lower, skeleton, index, { "leftlowerleg", "left_lowerleg", "leftleg", "leftcalf", "leftshin", "calf_l", "l_calf" }, 1)) profile.leftLowerLeg = index;
		if (FindRole(lower, skeleton, index, { "leftfoot", "left_foot", "foot_l", "l_foot" }, 1)) profile.leftFoot = index;
		if (FindRole(lower, skeleton, index, { "rightupperleg", "right_upperleg", "rightupleg", "rightthigh", "thigh_r", "r_thigh" }, -1)) profile.rightUpperLeg = index;
		if (FindRole(lower, skeleton, index, { "rightlowerleg", "right_lowerleg", "rightleg", "rightcalf", "rightshin", "calf_r", "r_calf" }, -1)) profile.rightLowerLeg = index;
		if (FindRole(lower, skeleton, index, { "rightfoot", "right_foot", "foot_r", "r_foot" }, -1)) profile.rightFoot = index;
		// Fallback spine/chest resolution when naming differs.
		if (profile.hips < 0)
		{
			for (int i = 0; i < static_cast<int>(skeleton.joints.size()); ++i)
			{
				if (skeleton.joints[static_cast<std::size_t>(i)].parent < 0)
				{
					profile.hips = i;
					break;
				}
			}
		}
		if (profile.spine < 0 && profile.hips >= 0)
		{
			for (int i = 0; i < static_cast<int>(skeleton.joints.size()); ++i)
			{
				if (i == profile.chest || i == profile.neck ||
					skeleton.joints[static_cast<std::size_t>(i)].parent != profile.hips)
					continue;
				const std::string candidate = LowerCopy(skeleton.joints[static_cast<std::size_t>(i)].name);
				if (candidate.find("spine") != std::string::npos ||
					candidate.find("torso") != std::string::npos ||
					candidate.find("chest") != std::string::npos)
				{
					profile.spine = i;
					break;
				}
			}
		}
		profile.assigned = profile.hips >= 0 || profile.leftFoot >= 0 || profile.rightFoot >= 0;
		skeleton.humanoid = profile;
	}

	bool SkeletonHumanoidValidate(const SkeletonAsset& skeleton, std::vector<std::string>& outIssues)
	{
		outIssues.clear();
		if (!skeleton.humanoid.assigned)
		{
			outIssues.push_back("No humanoid profile assigned; run Auto-Detect.");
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
		const int jointCount = static_cast<int>(skeleton.joints.size());
		std::vector<int> assignedBone(static_cast<std::size_t>(jointCount), -1);
		bool valid = true;
		for (int role = 0; role < roleCount; ++role)
		{
			const int bone = skeleton.humanoid.*roles[role];
			if (bone < 0)
			{
				if (required[role])
				{
					outIssues.push_back(std::string("Missing required role '") + roleNames[role] + "'.");
					valid = false;
				}
				continue;
			}
			if (bone >= jointCount)
			{
				outIssues.push_back(std::string("Role '") + roleNames[role] + "' has out-of-range bone index " +
					std::to_string(bone) + ".");
				valid = false;
				continue;
			}
			int& previousRole = assignedBone[static_cast<std::size_t>(bone)];
			if (previousRole >= 0)
			{
				outIssues.push_back(std::string("Role '") + roleNames[role] + "' shares bone '" +
					skeleton.joints[static_cast<std::size_t>(bone)].name + "' with role '" +
					roleNames[previousRole] + "'.");
				valid = false;
				continue;
			}
			previousRole = role;
		}
		return valid;
	}

	void CharacterEventsPush(Scene& scene, EntityId entity, const std::string& eventName)
	{
		if (auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity))
		{
			if (component->Events.size() < 64)
				component->Events.push_back(eventName);
		}
	}

	bool CharacterMovementModeSet(Scene& scene, EntityId entity, CharacterMovementMode mode)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component)
			return false;
		if (component->MovementMode != mode)
		{
			component->MovementMode = mode;
			component->Sliding = mode == CharacterMovementMode::Slide;
			CharacterEventsPush(scene, entity, "Mode:" +
				std::string(mode == CharacterMovementMode::Ladder ? "Ladder" :
					mode == CharacterMovementMode::Swim ? "Swim" :
					mode == CharacterMovementMode::Fly ? "Fly" :
					mode == CharacterMovementMode::Slide ? "Slide" : "Grounded"));
		}
		return true;
	}

	bool CharacterDropThroughRequest(Scene& scene, EntityId entity)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component)
			return false;
		component->DropThroughRequested = true;
		return true;
	}

	bool CharacterExternalVelocityAdd(Scene& scene, EntityId entity, const glm::vec3& velocityDelta)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component)
			return false;
		component->ExternalVelocity += velocityDelta;
		return true;
	}

	void CharacterCameraShakeAdd(Scene& scene, EntityId character, float amplitude, float duration)
	{
		Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId candidate) {
			auto* follow = registry.TryGet<FollowCameraComponent>(candidate);
			if (!follow || follow->Target != character)
				return;
			if (duration > follow->ShakeTimeRemaining)
			{
				follow->ShakeAmplitude = amplitude;
				follow->ShakeTimeRemaining = duration;
				follow->ShakeDuration = duration;
				follow->ShakeElapsed = 0.0f;
			}
		});
	}

	namespace
	{
		PhysicsSolver* CharacterSolverFind(RigidBodyComponent& body, const std::string& solverName)
		{
			for (PhysicsSolver& solver : body.Solvers)
			{
				if (solverName.empty() || solver.Name == solverName)
					return &solver;
			}
			return body.Solvers.empty() ? nullptr : &body.Solvers.front();
		}
	}

	bool CharacterHitReactionApply(Scene& scene, PhysicsWorld& physics, EntityId entity,
		const glm::vec3& impulseWorld, const std::string& solverName)
	{
		auto* body = scene.RegistryGet().TryGet<RigidBodyComponent>(entity);
		if (!body)
			return false;
		PhysicsSolver* solver = CharacterSolverFind(*body, solverName);
		if (!solver)
			return false;
		solver->Enabled = true;
		solver->DriveStrength = 0.0f;
		physics.ImpulseApply(scene, entity, solver->SkeletonSlot, solver->RootBone, impulseWorld);
		CharacterEventsPush(scene, entity, "HitReaction");
		return true;
	}

	bool CharacterGetUp(Scene& scene, EntityId entity, const std::string& solverName)
	{
		auto* body = scene.RegistryGet().TryGet<RigidBodyComponent>(entity);
		if (!body)
			return false;
		PhysicsSolver* solver = CharacterSolverFind(*body, solverName);
		if (!solver)
			return false;
		if (solver->DriveStrength <= 0.0f)
			solver->DriveStrength = 20.0f;
		CharacterEventsPush(scene, entity, "GetUp");
		return true;
	}

	int CharacterFootIkCount(const Scene& scene, EntityId entity)
	{
		const auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		return character ? static_cast<int>(character->FootIkEntries.size()) : 0;
	}

	const CharacterFootIkConfig* CharacterFootIkConfigGet(const Scene& scene, EntityId entity, int index)
	{
		const auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character || index < 0 || index >= static_cast<int>(character->FootIkEntries.size()))
			return nullptr;
		return &character->FootIkEntries[static_cast<std::size_t>(index)];
	}

	int CharacterFootIkConfigSet(Scene& scene, EntityId entity, int index,
		const CharacterFootIkConfig& config)
	{
		auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character || index < 0 || index > static_cast<int>(character->FootIkEntries.size()))
			return -1;
		if (index == static_cast<int>(character->FootIkEntries.size()))
		{
			character->FootIkEntries.push_back(config);
			return index;
		}
		character->FootIkEntries[static_cast<std::size_t>(index)] = config;
		return index;
	}

	bool CharacterFootIkRemove(Scene& scene, EntityId entity, int index)
	{
		auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character || index < 0 || index >= static_cast<int>(character->FootIkEntries.size()))
			return false;
		character->FootIkEntries.erase(character->FootIkEntries.begin() + index);
		if (index < static_cast<int>(character->FootIkStates.size()))
			character->FootIkStates.erase(character->FootIkStates.begin() + index);
		return true;
	}

	bool CharacterFootIkStateGet(const Scene& scene, EntityId entity, int index,
		CharacterFootIkState& out)
	{
		const auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character || index < 0 || index >= static_cast<int>(character->FootIkStates.size()))
			return false;
		out = character->FootIkStates[static_cast<std::size_t>(index)];
		return true;
	}

	bool CharacterPresetCapture(const Scene& scene, EntityId entity, CharacterPresetConfig& out)
	{
		const auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character)
			return false;
		out = CharacterPresetConfig{};
		out.Shape = character->Shape;
		out.BoxHalfExtents = character->BoxHalfExtents;
		out.Radius = character->Radius;
		out.Height = character->Height;
		out.CenterOffset = character->CenterOffset;
		out.Mass = character->Mass;
		out.GravityScale = character->GravityScale;
		out.MaxSlopeDegrees = character->MaxSlopeDegrees;
		out.StepHeight = character->StepHeight;
		out.SnapToGround = character->SnapToGround;
		out.WalkSpeed = character->WalkSpeed;
		out.RunSpeed = character->RunSpeed;
		out.SprintSpeed = character->SprintSpeed;
		out.CrouchSpeed = character->CrouchSpeed;
		out.CrouchHeight = character->CrouchHeight;
		out.LadderSpeed = character->LadderSpeed;
		out.SwimSpeed = character->SwimSpeed;
		out.FlySpeed = character->FlySpeed;
		out.SlideDeceleration = character->SlideDeceleration;
		out.JumpVelocity = character->JumpVelocity;
		out.MaxJumpCount = character->MaxJumpCount;
		out.RotationSpeed = character->RotationSpeed;
		out.VariableJumpHeight = character->VariableJumpHeight;
		out.JumpReleaseGravityMultiplier = character->JumpReleaseGravityMultiplier;
		out.InteractionDistance = character->InteractionDistance;
		if (const auto* name = scene.RegistryGet().TryGet<NameComponent>(entity))
			out.Name = name->Name;
		return true;
	}

	bool CharacterPresetApply(Scene& scene, EntityId entity, const CharacterPresetConfig& preset)
	{
		auto* character = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!character)
			return false;
		character->Shape = preset.Shape;
		character->BoxHalfExtents = preset.BoxHalfExtents;
		character->Radius = preset.Radius;
		character->Height = preset.Height;
		character->CenterOffset = preset.CenterOffset;
		character->Mass = preset.Mass;
		character->GravityScale = preset.GravityScale;
		character->MaxSlopeDegrees = preset.MaxSlopeDegrees;
		character->StepHeight = preset.StepHeight;
		character->SnapToGround = preset.SnapToGround;
		character->WalkSpeed = preset.WalkSpeed;
		character->RunSpeed = preset.RunSpeed;
		character->SprintSpeed = preset.SprintSpeed;
		character->CrouchSpeed = preset.CrouchSpeed;
		character->CrouchHeight = preset.CrouchHeight;
		character->LadderSpeed = preset.LadderSpeed;
		character->SwimSpeed = preset.SwimSpeed;
		character->FlySpeed = preset.FlySpeed;
		character->SlideDeceleration = preset.SlideDeceleration;
		character->JumpVelocity = preset.JumpVelocity;
		character->MaxJumpCount = preset.MaxJumpCount;
		character->RotationSpeed = preset.RotationSpeed;
		character->VariableJumpHeight = preset.VariableJumpHeight;
		character->JumpReleaseGravityMultiplier = preset.JumpReleaseGravityMultiplier;
		character->InteractionDistance = preset.InteractionDistance;
		return true;
	}

	bool CharacterPresetSaveFile(const std::string& path, const CharacterPresetConfig& preset)
	{
		if (path.empty())
			return false;
		std::ofstream out(path, std::ios::binary);
		if (!out)
			return false;
		out << "RuneCharacterPreset 1\n";
		out << "name " << std::quoted(preset.Name) << '\n';
		out << "shape " << static_cast<int>(preset.Shape) << '\n';
		out << "box " << preset.BoxHalfExtents.x << ' ' << preset.BoxHalfExtents.y << ' ' << preset.BoxHalfExtents.z << '\n';
		out << "radius " << preset.Radius << '\n';
		out << "height " << preset.Height << '\n';
		out << "offset " << preset.CenterOffset << '\n';
		out << "mass " << preset.Mass << '\n';
		out << "gravity " << preset.GravityScale << '\n';
		out << "slope " << preset.MaxSlopeDegrees << '\n';
		out << "step " << preset.StepHeight << '\n';
		out << "snap " << preset.SnapToGround << '\n';
		out << "speeds " << preset.WalkSpeed << ' ' << preset.RunSpeed << ' ' << preset.SprintSpeed << ' '
			<< preset.CrouchSpeed << ' ' << preset.CrouchHeight << ' ' << preset.LadderSpeed << ' '
			<< preset.SwimSpeed << ' ' << preset.FlySpeed << ' ' << preset.SlideDeceleration << '\n';
		out << "jump " << preset.JumpVelocity << ' ' << preset.MaxJumpCount << ' '
			<< preset.RotationSpeed << ' ' << (preset.VariableJumpHeight ? 1 : 0) << ' '
			<< preset.JumpReleaseGravityMultiplier << ' ' << preset.InteractionDistance << '\n';
		return out.good();
	}

	bool CharacterPresetLoadFile(const std::string& path, CharacterPresetConfig& out)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
			return false;
		std::string line;
		if (!std::getline(in, line) || line.rfind("RuneCharacterPreset", 0) != 0)
			return false;
		CharacterPresetConfig preset;
		while (std::getline(in, line))
		{
			std::istringstream row(line);
			std::string key;
			if (!(row >> key))
				continue;
			if (key == "name") row >> std::quoted(preset.Name);
			else if (key == "shape") { int value = 0; row >> value; preset.Shape = static_cast<CharacterBodyShape>(glm::clamp(value, 0, 2)); }
			else if (key == "box") row >> preset.BoxHalfExtents.x >> preset.BoxHalfExtents.y >> preset.BoxHalfExtents.z;
			else if (key == "radius") row >> preset.Radius;
			else if (key == "height") row >> preset.Height;
			else if (key == "offset") row >> preset.CenterOffset;
			else if (key == "mass") row >> preset.Mass;
			else if (key == "gravity") row >> preset.GravityScale;
			else if (key == "slope") row >> preset.MaxSlopeDegrees;
			else if (key == "step") row >> preset.StepHeight;
			else if (key == "snap") row >> preset.SnapToGround;
			else if (key == "speeds") row >> preset.WalkSpeed >> preset.RunSpeed >> preset.SprintSpeed
				>> preset.CrouchSpeed >> preset.CrouchHeight >> preset.LadderSpeed
				>> preset.SwimSpeed >> preset.FlySpeed >> preset.SlideDeceleration;
			else if (key == "jump")
			{
				int variable = 1;
				row >> preset.JumpVelocity >> preset.MaxJumpCount >> preset.RotationSpeed
					>> variable >> preset.JumpReleaseGravityMultiplier >> preset.InteractionDistance;
				preset.VariableJumpHeight = variable != 0;
			}
		}
		out = preset;
		return true;
	}

	bool CharacterEventConsume(Scene& scene, EntityId entity, std::string& outEvent)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component || component->Events.empty())
			return false;
		outEvent = component->Events.front();
		component->Events.erase(component->Events.begin());
		return true;
	}

	bool CharacterInputSet(Scene& scene, EntityId entity, float moveX, float moveY, bool jump)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component)
			return false;
		component->ExternalInputX = moveX;
		component->ExternalInputY = moveY;
		component->ExternalJumpRequested = component->ExternalJumpRequested || jump;
		return true;
	}

	bool CharacterJumpRequest(Scene& scene, EntityId entity)
	{
		auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity);
		if (!component)
			return false;
		component->ExternalJumpRequested = true;
		return true;
	}

	bool CharacterTeleport(Scene& scene, PhysicsWorld& physics, EntityId entity,
		const glm::vec3& worldPosition)
	{
		if (!scene.RegistryGet().Alive(entity))
			return false;
		const glm::mat4 world = EntityWorldTransformGet(scene, entity);
		const TransformDecomposition decomposition = TransformDecomposeGet(world);
		SetEntityWorldPositionRotation(scene, entity, worldPosition, decomposition.Rotation);
		physics.CharacterControllerReset(entity);
		if (auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity))
		{
			component->Velocity = glm::vec3(0.0f);
			component->JumpCount = 0;
			component->CoyoteTimer = 0.0f;
			component->JumpBufferTimer = 0.0f;
			component->Grounded = false;
			component->WasGrounded = false;
		}
		return true;
	}

	bool CharacterControllerUpdateEntity(Scene& scene, const AssetRegistry& assets,
		PhysicsWorld& physics, EntityId entity, float deltaTime,
		const float* cameraYawOverrideRadians)
	{
		Registry& registry = scene.RegistryGet();
		auto* component = registry.TryGet<CharacterControllerComponent>(entity);
		if (!component || !component->Enabled || deltaTime <= 0.000001f)
			return false;
		if (!registry.Alive(entity) || !registry.TryGet<TransformComponent>(entity))
			return false;
		DetectCharacterModelForwardOffset(scene, assets, entity, *component);

		const InputSystem& input = InputSystemGet();
		float inX = 0.0f;
		float inY = 0.0f;
		bool jumpPressed = false;
		bool jumpHeld = false;
		bool sprint = false;
		bool crouch = false;
		bool slidePressed = false;
		bool slideHeld = false;
		bool dropThroughPressed = false;
		bool interactPressed = false;
		if (component->UseInput)
		{
			input.Value2DGet(component->ActionMove, inX, inY);
			jumpPressed = input.PressedGet(component->ActionJump);
			jumpHeld = input.ValueGet(component->ActionJump) > 0.5f;
			sprint = input.ValueGet(component->ActionSprint) > 0.5f;
			crouch = input.ValueGet(component->ActionCrouch) > 0.5f;
			slidePressed = input.PressedGet(component->ActionSlide);
			slideHeld = input.ValueGet(component->ActionSlide) > 0.5f;
			dropThroughPressed = input.PressedGet(component->ActionDropThrough);
			interactPressed = input.PressedGet(component->ActionInteract);
		}
		inX += component->ExternalInputX;
		inY += component->ExternalInputY;
		jumpPressed = jumpPressed || component->ExternalJumpRequested;
		component->ExternalInputX = 0.0f;
		component->ExternalInputY = 0.0f;
		component->ExternalJumpRequested = false;
		const float inputLength = glm::length(glm::vec2(inX, inY));
		if (inputLength > 1.0f)
		{
			inX /= inputLength;
			inY /= inputLength;
		}

		component->DropThroughTimer = (std::max)(0.0f, component->DropThroughTimer - deltaTime);
		if (dropThroughPressed || component->DropThroughRequested)
		{
			component->DropThroughTimer = 0.25f;
			component->DropThroughRequested = false;
			if (component->Grounded)
				CharacterEventsPush(scene, entity, "DropThrough");
		}

		const bool prevGrounded = component->Grounded;
		const bool prevWall = component->WallHit;
		const float prevVelocityY = component->Velocity.y;
		const float currentSpeedBefore = std::sqrt(component->Velocity.x * component->Velocity.x +
			component->Velocity.z * component->Velocity.z);

		// Crouch/stand clearance. A blocked stand keeps the crouch active until
		// the overhead shape sweep is clear.
		bool wantCrouch = crouch || component->MovementMode == CharacterMovementMode::Slide;
		component->CrouchBlocked = false;
		if (!wantCrouch && component->Crouching && component->Grounded)
		{
			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const glm::vec3 position(world[3]);
			const float headRadius = (std::max)(0.05f,
				component->Shape == CharacterBodyShape::Box
					? (std::min)(component->BoxHalfExtents.x, component->BoxHalfExtents.z) * 0.9f
					: component->Radius * 0.9f);
			const float currentTop = component->CenterOffset + component->CrouchHeight;
			const float desiredTop = component->CenterOffset + component->Height;
			if (desiredTop > currentTop + 0.001f)
			{
				PhysicsWorld::RaycastHit headHit;
				const glm::vec3 origin = position + glm::vec3(0.0f, currentTop + headRadius, 0.0f);
				component->CrouchBlocked = physics.SphereCast(origin, headRadius,
					glm::vec3(0.0f, 1.0f, 0.0f), desiredTop - currentTop + 0.02f, headHit,
					entity, component->CollisionMask, static_cast<std::int32_t>(component->CollisionLayer));
			}
		}
		if (component->CrouchBlocked)
			wantCrouch = true;
		component->Crouching = wantCrouch;
		if (component->CrouchBlocked && !component->WasCrouchingBlocked)
			CharacterEventsPush(scene, entity, "CrouchBlocked");
		component->WasCrouchingBlocked = component->CrouchBlocked;

		const bool freeMode = component->MovementMode == CharacterMovementMode::Ladder ||
			component->MovementMode == CharacterMovementMode::Swim ||
			component->MovementMode == CharacterMovementMode::Fly;

		// Jump buffering and coyote time. Free-vertical modes consume Jump as
		// an up axis instead of a one-shot jump.
		if (jumpPressed && !freeMode)
			component->JumpBufferTimer = component->JumpBuffer;
		else
			component->JumpBufferTimer = (std::max)(0.0f, component->JumpBufferTimer - deltaTime);
		if (component->Grounded)
			component->CoyoteTimer = component->CoyoteTime;
		else
			component->CoyoteTimer = (std::max)(0.0f, component->CoyoteTimer - deltaTime);
		bool jump = false;
		if (!freeMode && component->JumpBufferTimer > 0.0f &&
			(component->Grounded || component->CoyoteTimer > 0.0f || component->JumpCount < component->MaxJumpCount))
		{
			jump = true;
			component->JumpCount = (component->Grounded || component->CoyoteTimer > 0.0f) ? 1 : component->JumpCount + 1;
			component->JumpBufferTimer = 0.0f;
			component->CoyoteTimer = 0.0f;
			CharacterEventsPush(scene, entity, "Jump");
		}

		// Root motion produced by the animation state machine this frame.
		glm::vec3 rootMotion(0.0f);
		float rootYawQuantity = 0.0f;
		if (auto* animation = registry.TryGet<AnimationComponent>(entity))
		{
			if (animation->HasPendingRootMotion)
			{
				if (component->EnableRootMotion)
				{
					const float rootScale = component->RootMotionScale;
					const float yaw = CharacterVisualYawGet(scene, entity, *component);
					const glm::mat4 yawRotation = glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0.0f, 1.0f, 0.0f));
					rootMotion = glm::vec3(yawRotation * glm::vec4(animation->PendingRootMotion, 0.0f)) * rootScale;
					rootYawQuantity = animation->PendingRootYawDegrees * rootScale;
				}
				animation->PendingRootMotion = glm::vec3(0.0f);
				animation->PendingRootYawDegrees = 0.0f;
				animation->HasPendingRootMotion = false;
			}
		}

		// Camera-relative input basis. The Rig Editor supplies its own viewport
		// yaw so preview movement never depends on an invisible scene camera.
		const float characterYaw = CharacterVisualYawGet(scene, entity, *component);
		const float basisYaw = component->CameraRelative
			? CameraYawGet(scene, entity, cameraYawOverrideRadians, characterYaw)
			: characterYaw;
		const glm::vec3 forward(-std::sin(basisYaw), 0.0f, -std::cos(basisYaw));
		const glm::vec3 right(std::cos(basisYaw), 0.0f, -std::sin(basisYaw));
		glm::vec3 desiredDirection = forward * inY + right * inX;
		const float desiredMagnitude = glm::length(desiredDirection);
		if (desiredMagnitude > 1.0f)
			desiredDirection /= desiredMagnitude;
		const float clampedInput = (std::min)(1.0f, desiredMagnitude);

		// Slide entry/exit. Sprint + crouch while moving enters a slide
		// automatically; the Slide action enters from any grounded state.
		const glm::vec2 currentHorizontal(component->Velocity.x, component->Velocity.z);
		const float currentSpeed = glm::length(currentHorizontal);
		const bool slideRequested = slidePressed || (sprint && crouch && component->Grounded &&
			currentSpeed > component->WalkSpeed * 1.05f);
		if (component->MovementMode != CharacterMovementMode::Slide && slideRequested &&
			component->Grounded && !freeMode)
		{
			component->MovementMode = CharacterMovementMode::Slide;
			component->Sliding = true;
			glm::vec3 slideDirection(currentSpeed > 0.25f ? component->Velocity.x : desiredDirection.x,
				0.0f, currentSpeed > 0.25f ? component->Velocity.z : desiredDirection.z);
			if (glm::length(slideDirection) < 0.001f)
				slideDirection = forward;
			component->SlideDirection = glm::normalize(slideDirection);
			component->SlideSpeedCurrent = glm::clamp(
				(std::max)(currentSpeed, component->SlideSpeed * 0.75f), 0.0f, component->SlideSpeed);
			component->Crouching = true;
			CharacterEventsPush(scene, entity, "SlideStart");
		}
		if (component->MovementMode == CharacterMovementMode::Slide)
		{
			component->Sliding = true;
			component->Crouching = true;
			const bool exitSlide = (!component->Grounded && component->Velocity.y < -1.0f) ||
				(component->Grounded && currentSpeed < 1.2f && !slideHeld && !crouch) ||
				(jump && component->Grounded);
			if (exitSlide)
			{
				component->MovementMode = CharacterMovementMode::Grounded;
				component->Sliding = false;
				CharacterEventsPush(scene, entity, "SlideEnd");
			}
		}
		else
		{
			component->Sliding = false;
		}

		glm::vec2 targetHorizontal(0.0f);
		float verticalVelocity = 0.0f;
		float acceleration = component->Acceleration;
		if (component->MovementMode == CharacterMovementMode::Ladder)
		{
			targetHorizontal = glm::vec2(right.x * inX * component->LadderSpeed, right.z * inX * component->LadderSpeed);
			verticalVelocity = inY * component->LadderSpeed;
		}
		else if (component->MovementMode == CharacterMovementMode::Swim)
		{
			targetHorizontal = glm::vec2(desiredDirection.x, desiredDirection.z) *
				(component->SwimSpeed * clampedInput);
			verticalVelocity = (jumpHeld ? 1.0f : 0.0f) * component->SwimSpeed * 0.8f -
				(crouch ? 1.0f : 0.0f) * component->SwimSpeed * 0.8f - 0.25f;
		}
		else if (component->MovementMode == CharacterMovementMode::Fly)
		{
			const float verticalInput = (jumpHeld ? 1.0f : 0.0f) - (crouch ? 1.0f : 0.0f);
			targetHorizontal = glm::vec2(desiredDirection.x, desiredDirection.z) *
				(component->FlySpeed * clampedInput);
			verticalVelocity = verticalInput * component->FlySpeed;
		}
		else if (component->MovementMode == CharacterMovementMode::Slide)
		{
			const glm::vec2 direction(component->SlideDirection.x, component->SlideDirection.z);
			component->SlideSpeedCurrent = (std::max)(0.0f,
				component->SlideSpeedCurrent - component->SlideDeceleration * deltaTime);
			targetHorizontal = glm::length(direction) > 0.001f
				? glm::normalize(direction) * component->SlideSpeedCurrent : glm::vec2(0.0f);
			acceleration = 10000.0f;
		}
		else
		{
			float moveSpeed = component->RunSpeed;
			if (component->Crouching)
				moveSpeed = component->CrouchSpeed;
			else if (sprint)
				moveSpeed = component->SprintSpeed;
			else if (clampedInput > 0.0f && clampedInput < 0.55f)
				moveSpeed = component->WalkSpeed;
			const float surfaceFriction = glm::clamp(component->GroundFriction, 0.0f, 2.0f);
			const float surfaceSpeed = glm::clamp(0.75f + surfaceFriction * 0.5f, 0.5f, 1.35f);
			moveSpeed *= surfaceSpeed;
			const glm::vec3 inputVelocity = desiredDirection * (moveSpeed * clampedInput);
			targetHorizontal = glm::vec2(inputVelocity.x + rootMotion.x / deltaTime,
				inputVelocity.z + rootMotion.z / deltaTime);
			if (component->Grounded)
			{
				targetHorizontal.x += component->GroundVelocity.x;
				targetHorizontal.y += component->GroundVelocity.z;
			}
			targetHorizontal.x += component->ExternalVelocity.x;
			targetHorizontal.y += component->ExternalVelocity.z;
			acceleration = component->Acceleration * glm::clamp(0.5f + surfaceFriction, 0.5f, 2.0f);
			if (!component->Grounded)
				acceleration *= (std::max)(0.0f, component->AirControl);
			if (glm::length(targetHorizontal) < 0.0001f && component->Grounded)
				acceleration = component->Deceleration;
		}
		const glm::vec2 nextHorizontal = Approach2D(currentHorizontal, targetHorizontal, acceleration * deltaTime);
		component->ExternalVelocity *= std::exp(-3.0f * deltaTime);

		// Facing: one explicit mode owns manual character rotation. Root motion
		// yaw, when enabled and present, takes precedence for that frame.
		const float currentYaw = CharacterVisualYawGet(scene, entity, *component);
		const bool rootYawDriven = component->EnableRootMotion && std::abs(rootYawQuantity) > 0.0001f;
		float targetYaw = currentYaw;
		bool rotateFacing = false;
		if (!rootYawDriven && component->MovementMode == CharacterMovementMode::Grounded)
		{
			switch (component->FacingMode)
			{
			case CharacterFacingMode::Camera:
				targetYaw = basisYaw;
				rotateFacing = true;
				break;
			case CharacterFacingMode::Movement:
				if (clampedInput > 0.05f)
				{
					targetYaw = std::atan2(-desiredDirection.x, -desiredDirection.z);
					rotateFacing = true;
				}
				break;
			case CharacterFacingMode::None:
			default:
				break;
			}
		}
		else if (!rootYawDriven && (component->MovementMode == CharacterMovementMode::Ladder ||
			component->MovementMode == CharacterMovementMode::Swim ||
			component->MovementMode == CharacterMovementMode::Fly))
		{
			if (component->FacingMode == CharacterFacingMode::Camera)
			{
				targetYaw = basisYaw;
				rotateFacing = true;
			}
		}
		const float yawDelta = ShortestAngleDelta(currentYaw, targetYaw);
		if (rotateFacing && std::abs(yawDelta) > 0.0001f)
		{
			const float maxStep = glm::radians((std::max)(0.0f, component->RotationSpeed)) * deltaTime;
			const float step = glm::clamp(yawDelta, -maxStep, maxStep);
			CharacterVisualYawSet(scene, entity, *component, currentYaw + step);
		}

		PhysicsWorld::CharacterSettings settings;
		settings.Radius = component->Radius;
		settings.Height = ((component->Crouching && component->Grounded) || component->Sliding)
			? component->CrouchHeight : component->Height;
		settings.CenterOffset = component->CenterOffset;
		settings.Mass = component->Mass;
		settings.GravityScale = component->GravityScale;
		settings.MaxSlopeDegrees = component->MaxSlopeDegrees;
		settings.StepHeight = component->StepHeight;
		settings.SnapToGround = component->SnapToGround;
		settings.SkinWidth = component->SkinWidth;
		settings.PushStrength = component->PushStrength;
		settings.CollisionLayer = component->CollisionLayer;
		settings.CollisionMask = component->CollisionMask;
		settings.Shape = static_cast<int>(component->Shape);
		settings.BoxHalfExtents = component->BoxHalfExtents;
		settings.IgnoreOneWay = component->DropThroughTimer > 0.0f;
		settings.FreeVertical = freeMode;
		if (!freeMode && !jump && component->VariableJumpHeight && component->Jumping &&
			!jumpHeld && component->Velocity.y > 0.25f)
		{
			settings.ExtraGravityScale = (std::max)(1.0f, component->JumpReleaseGravityMultiplier);
		}
		const glm::vec3 desiredVelocity(nextHorizontal.x,
			jump ? component->JumpVelocity : verticalVelocity, nextHorizontal.y);
		PhysicsWorld::CharacterState state;
		if (!physics.CharacterControllerStep(scene, entity, settings, desiredVelocity, jump, deltaTime, state))
			return false;

		component->Velocity = state.Velocity;
		component->GroundNormal = state.GroundNormal;
		component->GroundVelocity = state.GroundVelocity;
		component->GroundAngularVelocity = state.GroundAngularVelocity;
		component->GroundVelocityY = state.GroundVelocity.y;
		component->GroundFriction = state.GroundFriction;
		component->GroundEntity = state.GroundEntity;
		component->Grounded = state.Grounded;
		component->OnSteepSlope = state.OnSteepSlope;
		component->WallHit = state.WallHit;
		component->Jumping = !state.Grounded && component->Velocity.y > 0.25f;
		std::string surfaceName = "Default";
		if (state.GroundEntity != InvalidEntityId)
		{
			if (const auto* body = registry.TryGet<RigidBodyComponent>(state.GroundEntity))
				surfaceName = body->SurfaceName.empty() ? "Default" : body->SurfaceName;
		}
		if (state.Grounded && surfaceName != component->GroundSurface)
		{
			component->GroundSurface = surfaceName;
			CharacterEventsPush(scene, entity, "Surface:" + surfaceName);
		}
		if (state.Grounded)
		{
			component->JumpCount = 0;
			if (!prevGrounded && prevVelocityY < -0.5f)
				CharacterEventsPush(scene, entity, "Landed");
		}
		if (state.WallHit && !prevWall)
			CharacterEventsPush(scene, entity, "WallHit");
		component->WasGrounded = prevGrounded;

		if (std::abs(rootYawQuantity) > 0.0001f)
		{
			const float yawAfterStep = CharacterVisualYawGet(scene, entity, *component);
			CharacterVisualYawSet(scene, entity, *component, yawAfterStep + glm::radians(rootYawQuantity));
		}
		if (state.Grounded && std::abs(state.GroundAngularVelocity.y) > 0.0001f)
		{
			const float yawAfterStep = CharacterVisualYawGet(scene, entity, *component);
			CharacterVisualYawSet(scene, entity, *component,
				yawAfterStep + state.GroundAngularVelocity.y * deltaTime);
		}
		if (interactPressed)
		{
			const glm::mat4 world = EntityWorldTransformGet(scene, entity);
			const glm::vec3 position(world[3]);
			const float interactionYaw = EntityWorldYawGet(scene, entity);
			const glm::vec3 interactionForward(-std::sin(interactionYaw), 0.0f, -std::cos(interactionYaw));
			const glm::vec3 origin = position + glm::vec3(0.0f,
				component->CenterOffset + component->Height * 0.6f, 0.0f);
			PhysicsWorld::RaycastHit interactHit;
			component->LastInteractEntity = InvalidEntityId;
			if (physics.Raycast(origin, interactionForward, component->InteractionDistance, interactHit,
				entity, component->CollisionMask, static_cast<std::int32_t>(component->CollisionLayer)))
			{
				component->LastInteractEntity = interactHit.Entity;
				CharacterEventsPush(scene, entity, "Interact");
				if (const auto* name = registry.TryGet<NameComponent>(interactHit.Entity))
					CharacterEventsPush(scene, entity, "Interact:" + name->Name);
			}
		}

		// Drive standard animation parameters so a default state machine works
		// without scripts.
		if (auto* animation = registry.TryGet<AnimationComponent>(entity))
		{
			if (component->DriveAnimationParameters)
			{
				const float horizontalSpeed = std::sqrt(component->Velocity.x * component->Velocity.x +
					component->Velocity.z * component->Velocity.z);
				AnimationParameterSet(*animation, component->ParamSpeed, horizontalSpeed);
				AnimationParameterSet(*animation, component->ParamGrounded, state.Grounded ? 1.0f : 0.0f);
				AnimationParameterSet(*animation, component->ParamVerticalVelocity, component->Velocity.y);
				AnimationParameterSet(*animation, component->ParamJump, jump ? 1.0f : 0.0f);
				AnimationParameterSet(*animation, component->ParamCrouch, component->Crouching ? 1.0f : 0.0f);
				AnimationParameterSet(*animation, component->ParamMoveX, inX);
				AnimationParameterSet(*animation, component->ParamMoveY, inY);
			}
		}

		// Persistent foot IK through raycast-controlled IK targets. Any number of
		// foot/end-effector entries are solved independently in configured order.
		component->FootIkStates.clear();
		if (component->FootIkEnabled && !component->FootIkEntries.empty())
		{
			component->FootIkStates.resize(component->FootIkEntries.size());
			for (std::size_t footIndex = 0; footIndex < component->FootIkEntries.size(); ++footIndex)
			{
				const CharacterFootIkConfig& foot = component->FootIkEntries[footIndex];
				CharacterFootIkState& footState = component->FootIkStates[footIndex];
				footState = CharacterFootIkState{};
				if (!foot.Enabled || foot.ControlBone.empty() || foot.FootBone.empty())
					continue;
				if (state.Grounded && !jump)
				{
					const bool hit = RigFootPlacementSolve(scene, assets, physics, entity, component->SkeletonSlot,
						foot.FootBone, foot.ControlBone, foot.RaycastDistance, foot.GroundOffset, foot.Weight,
						foot.AlignToGround ? &state.GroundNormal : nullptr,
						&footState.GroundPoint, &footState.GroundNormal);
					footState.Grounded = hit;
					footState.Applied = hit && foot.Weight > 0.0001f;
					footState.Weight = hit ? glm::clamp(foot.Weight, 0.0f, 1.0f) : 0.0f;
				}
				else
				{
					RigControlBoneLocalTransformReset(scene, assets, entity, component->SkeletonSlot,
						foot.ControlBone);
				}
			}
		}
		return true;
	}

	// Look input must update the camera yaw before characters consume it for
	// camera-relative movement and camera-facing rotation. Camera placement is
	// applied after character movement so tracking never trails by a frame.
	void CharacterFollowCamerasLookUpdate(Scene& scene, float deltaTime)
	{
		if (deltaTime <= 0.000001f)
			return;
		Registry& registry = scene.RegistryGet();
		const InputSystem& input = InputSystemGet();
		registry.EachEntity([&](EntityId cameraEntity) {
			auto* follow = registry.TryGet<FollowCameraComponent>(cameraEntity);
			if (!follow || !follow->Enabled || follow->ActionLook.empty())
				return;
			if (follow->Mode == FollowCameraMode::LockOn && follow->LockTarget != InvalidEntityId &&
				registry.Alive(follow->LockTarget))
				return;
			float lookX = 0.0f;
			float lookY = 0.0f;
			input.Value2DGet(follow->ActionLook, lookX, lookY);
			const float sensitivity = (std::max)(0.0f, follow->Sensitivity);
			follow->Yaw -= lookX * sensitivity * deltaTime;
			follow->Pitch = glm::clamp(follow->Pitch + lookY * sensitivity * deltaTime,
				follow->MinPitch, follow->MaxPitch);
		});
	}

	void CharacterControllersNormalize(Scene& scene, const AssetRegistry& assets)
	{
		std::vector<EntityId> controllers;
		scene.RegistryGet().EachEntity([&](EntityId entity) {
			if (scene.RegistryGet().TryGet<CharacterControllerComponent>(entity))
				controllers.push_back(entity);
		});
		for (const EntityId entity : controllers)
		{
			if (auto* component = scene.RegistryGet().TryGet<CharacterControllerComponent>(entity))
				DetectCharacterModelForwardOffset(scene, assets, entity, *component);
		}
	}

	void CharacterControllersUpdate(Scene& scene, const AssetRegistry& assets,
		PhysicsWorld& physics, float deltaTime, bool updateFollowCameras,
		const float* cameraYawOverrideRadians)
	{
		if (updateFollowCameras)
			CharacterFollowCamerasLookUpdate(scene, deltaTime);
		std::vector<EntityId> controllers;
		scene.RegistryGet().EachEntity([&](EntityId entity) {
			if (scene.RegistryGet().TryGet<CharacterControllerComponent>(entity))
				controllers.push_back(entity);
		});
		for (const EntityId entity : controllers)
			CharacterControllerUpdateEntity(scene, assets, physics, entity, deltaTime,
				cameraYawOverrideRadians);
		if (updateFollowCameras)
			CharacterFollowCamerasUpdate(scene, physics, deltaTime);
	}

	const FollowCameraComponent* CharacterFollowCameraFind(const Scene& scene, EntityId character)
	{
		const FollowCameraComponent* found = nullptr;
		scene.RegistryGet().EachEntity([&](EntityId candidate) {
			if (found)
				return;
			const auto* follow = scene.RegistryGet().TryGet<FollowCameraComponent>(candidate);
			if (follow && follow->Target == character)
				found = follow;
		});
		return found;
	}

	FollowCameraComponent* CharacterFollowCameraFind(Scene& scene, EntityId character)
	{
		FollowCameraComponent* found = nullptr;
		scene.RegistryGet().EachEntity([&](EntityId candidate) {
			if (found)
				return;
			auto* follow = scene.RegistryGet().TryGet<FollowCameraComponent>(candidate);
			if (follow && follow->Target == character)
				found = follow;
		});
		return found;
	}

	FollowCameraComponent* CharacterFollowCameraEnsure(Scene& scene, EntityId character)
	{
		Registry& registry = scene.RegistryGet();
		if (!registry.Alive(character))
			return nullptr;
		EntityId cameraEntity = InvalidEntityId;
		registry.EachEntity([&](EntityId candidate) {
			if (cameraEntity != InvalidEntityId)
				return;
			if (const auto* follow = registry.TryGet<FollowCameraComponent>(candidate);
				follow && follow->Target == character)
				cameraEntity = candidate;
		});
		const auto* characterComponent = registry.TryGet<CharacterControllerComponent>(character);
		if (cameraEntity == InvalidEntityId)
		{
			cameraEntity = scene.CreateEntity("Character Camera");
			registry.Emplace<CameraComponent>(cameraEntity, CameraComponent{ 60.0f, 0.1f, 1000.0f, true });
			FollowCameraComponent follow;
			follow.Target = character;
			follow.ActionLook = "Look";
			if (characterComponent)
			{
				follow.Distance = (std::max)(3.5f, characterComponent->Height * 1.65f);
				follow.PivotHeight = characterComponent->CenterOffset + characterComponent->Height * 0.62f;
			}
			follow.Yaw = glm::degrees(characterComponent
				? CharacterVisualYawGet(scene, character, *characterComponent)
				: EntityWorldYawGet(scene, character));
			registry.Emplace<FollowCameraComponent>(cameraEntity, follow);
		}
		else if (!registry.TryGet<CameraComponent>(cameraEntity))
			registry.Emplace<CameraComponent>(cameraEntity, CameraComponent{ 60.0f, 0.1f, 1000.0f, true });
		registry.EachEntity([&](EntityId candidate) {
			if (candidate != cameraEntity)
			{
				if (auto* camera = registry.TryGet<CameraComponent>(candidate))
					camera->Primary = false;
			}
		});
		if (auto* camera = registry.TryGet<CameraComponent>(cameraEntity))
			camera->Primary = true;
		return registry.TryGet<FollowCameraComponent>(cameraEntity);
	}

	void CharacterFollowCamerasUpdate(Scene& scene, PhysicsWorld& physics, float deltaTime)
	{
		Registry& registry = scene.RegistryGet();
		registry.EachEntity([&](EntityId cameraEntity) {
			auto* follow = registry.TryGet<FollowCameraComponent>(cameraEntity);
			if (!follow || !follow->Enabled || follow->Target == InvalidEntityId ||
				!registry.Alive(follow->Target) || !registry.TryGet<TransformComponent>(cameraEntity))
			{
				return;
			}
			if (deltaTime <= 0.000001f)
				return;

			const InputSystem& input = InputSystemGet();
			float aimInput = 0.0f;
			if (!follow->ActionAim.empty())
				aimInput = input.ValueGet(follow->ActionAim);
			const float aimTarget = follow->Mode == FollowCameraMode::Aim ? 1.0f : glm::clamp(aimInput, 0.0f, 1.0f);
			const float aimDelta = glm::clamp(aimTarget - follow->AimBlend,
				-8.0f * deltaTime, 8.0f * deltaTime);
			follow->AimBlend = glm::clamp(follow->AimBlend + aimDelta, 0.0f, 1.0f);

			const glm::mat4 targetWorld = EntityWorldTransformGet(scene, follow->Target);
			const glm::vec3 targetPosition(targetWorld[3]);
			glm::vec3 pivot = targetPosition + glm::vec3(0.0f, follow->PivotHeight + follow->HeightOffset, 0.0f) + follow->Offset;
			if (follow->Mode == FollowCameraMode::LockOn && follow->LockTarget != InvalidEntityId &&
				registry.Alive(follow->LockTarget))
			{
				const glm::mat4 lockWorld = EntityWorldTransformGet(scene, follow->LockTarget);
				glm::vec3 lookDirection = glm::vec3(lockWorld[3]) + glm::vec3(0.0f, 1.0f, 0.0f) - pivot;
				if (glm::length(lookDirection) > 0.001f)
				{
					lookDirection = glm::normalize(lookDirection);
					follow->Yaw = glm::degrees(std::atan2(-lookDirection.x, -lookDirection.z));
					follow->Pitch = glm::clamp(glm::degrees(-std::asin(glm::clamp(lookDirection.y, -1.0f, 1.0f))),
						follow->MinPitch, follow->MaxPitch);
				}
			}
			const float yawRadians = glm::radians(follow->Yaw);
			const float pitchRadians = glm::radians(follow->Pitch);
			const glm::vec3 back(std::sin(yawRadians) * std::cos(pitchRadians),
				std::sin(pitchRadians), std::cos(yawRadians) * std::cos(pitchRadians));
			const glm::vec3 right(std::cos(yawRadians), 0.0f, -std::sin(yawRadians));
			const float shoulderBlend = follow->Mode == FollowCameraMode::Shoulder ||
				follow->Mode == FollowCameraMode::Aim ? 1.0f : 0.0f;
			const glm::vec3 shoulderOffset = right * (follow->ShoulderOffset * shoulderBlend);
			const glm::vec3 lookPivot = pivot + shoulderOffset;
			const float aimScale = glm::mix(1.0f, glm::clamp(follow->AimDistanceScale, 0.1f, 2.0f), follow->AimBlend);
			float distance = (std::max)(0.2f, follow->Distance * aimScale);
			if (follow->Collision)
			{
				PhysicsWorld::RaycastHit hit;
				if (physics.Raycast(lookPivot, back, distance, hit, follow->Target,
					follow->CollisionMask, static_cast<std::int32_t>(follow->CollisionLayer)))
					distance = (std::max)(0.2f, hit.Distance - follow->CollisionRadius);
			}
			if (follow->CurrentDistance < 0.0f)
				follow->CurrentDistance = distance;
			else
			{
				const float alpha = 1.0f - std::exp(-(std::max)(0.0f, follow->Lag) * deltaTime);
				follow->CurrentDistance = glm::mix(follow->CurrentDistance, distance, glm::clamp(alpha, 0.0f, 1.0f));
			}
			glm::vec3 shakeOffset(0.0f);
			if (follow->ShakeTimeRemaining > 0.0f)
			{
				follow->ShakeTimeRemaining = (std::max)(0.0f, follow->ShakeTimeRemaining - deltaTime);
				if (follow->ShakeDuration <= 0.0001f)
					follow->ShakeDuration = follow->ShakeTimeRemaining + deltaTime;
				follow->ShakeElapsed += deltaTime;
				const float envelope = glm::clamp(follow->ShakeTimeRemaining /
					(std::max)(0.0001f, follow->ShakeDuration), 0.0f, 1.0f);
				const float phase = follow->ShakeElapsed * follow->ShakeFrequency;
				shakeOffset = right * (std::sin(phase) * follow->ShakeAmplitude * envelope) +
					glm::vec3(0.0f, 1.0f, 0.0f) *
					(std::cos(phase * 1.31f) * follow->ShakeAmplitude * 0.65f * envelope);
				if (follow->ShakeTimeRemaining <= 0.0f)
				{
					follow->ShakeAmplitude = 0.0f;
					follow->ShakeDuration = 0.0f;
					follow->ShakeElapsed = 0.0f;
				}
			}
			const glm::vec3 cameraPosition = lookPivot + back * follow->CurrentDistance + shakeOffset;
			const glm::vec3 forward = glm::normalize(lookPivot - cameraPosition);
			const glm::quat rotation = glm::quatLookAt(forward, glm::vec3(0.0f, 1.0f, 0.0f));
			SetEntityWorldPositionRotation(scene, cameraEntity, cameraPosition, rotation);
			const float fov = glm::mix(follow->BaseFov, follow->AimFov, follow->AimBlend);
			follow->Fov = fov;
			if (auto* camera = registry.TryGet<CameraComponent>(cameraEntity))
				camera->FieldOfView = fov;
		});
	}

	void CharacterAnimationPresetApply(Scene& scene, const AssetRegistry& assets, EntityId entity, int skeletonSlot)
	{
		Registry& registry = scene.RegistryGet();
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model || model->animationIds.empty())
			return;
		(void)skeletonSlot;
		auto* animation = registry.TryGet<AnimationComponent>(entity);
		if (!animation)
		{
			auto& added = registry.Emplace<AnimationComponent>(entity);
			added.Playing = true;
			added.Animation = model->primaryAnimationId;
			animation = &added;
		}
		if (!animation->States.empty())
			return;

		EnsureAnimationParameter(*animation, "Speed", AnimationParameterType::Float, 0.0f);
		EnsureAnimationParameter(*animation, "Grounded", AnimationParameterType::Float, 1.0f);
		EnsureAnimationParameter(*animation, "VerticalVelocity", AnimationParameterType::Float, 0.0f);
		EnsureAnimationParameter(*animation, "Jump", AnimationParameterType::Trigger, 0.0f);
		EnsureAnimationParameter(*animation, "Crouch", AnimationParameterType::Float, 0.0f);
		EnsureAnimationParameter(*animation, "MoveX", AnimationParameterType::Float, 0.0f);
		EnsureAnimationParameter(*animation, "MoveY", AnimationParameterType::Float, 0.0f);

		const int idle = FindClipByName(assets, *model, { "idle", "stand", "basic" });
		const int walk = FindClipByName(assets, *model, { "walk" });
		const int run = FindClipByName(assets, *model, { "run", "jog", "sprint" });
		const int jump = FindClipByName(assets, *model, { "jump", "leap" });
		const int fall = FindClipByName(assets, *model, { "fall", "air" });
		const int land = FindClipByName(assets, *model, { "land" });
		const int crouch = FindClipByName(assets, *model, { "crouch", "sneak" });
		if (idle < 0 && walk < 0 && run < 0 && jump < 0 && fall < 0)
			return;

		AddState(*animation, assets, "Idle", idle >= 0 ? static_cast<AssetId>(idle) : model->primaryAnimationId, 0.0f, 0.0f);
		AddState(*animation, assets, "Walk", walk >= 0 ? static_cast<AssetId>(walk) : INVALID_ASSET_ID, 240.0f, 0.0f);
		AddState(*animation, assets, "Run", run >= 0 ? static_cast<AssetId>(run) : INVALID_ASSET_ID, 480.0f, 0.0f);
		AddState(*animation, assets, "Jump", jump >= 0 ? static_cast<AssetId>(jump) : INVALID_ASSET_ID, 240.0f, -130.0f, false);
		AddState(*animation, assets, "Fall", fall >= 0 ? static_cast<AssetId>(fall) : INVALID_ASSET_ID, 480.0f, -130.0f);
		AddState(*animation, assets, "Land", land >= 0 ? static_cast<AssetId>(land) : INVALID_ASSET_ID, 720.0f, -130.0f, false);
		AddState(*animation, assets, "Crouch", crouch >= 0 ? static_cast<AssetId>(crouch) : INVALID_ASSET_ID, 0.0f, 140.0f);

		if (StateExists(*animation, "Idle") && StateExists(*animation, "Walk"))
		{
			AddTransition(*animation, "Idle", "Walk", "Speed", AnimationTransitionCompare::Greater, 0.15f, 0.15f);
			AddTransition(*animation, "Walk", "Idle", "Speed", AnimationTransitionCompare::Less, 0.15f, 0.2f);
		}
		if (StateExists(*animation, "Walk") && StateExists(*animation, "Run"))
		{
			AddTransition(*animation, "Walk", "Run", "Speed", AnimationTransitionCompare::Greater, 4.0f, 0.15f);
			AddTransition(*animation, "Run", "Walk", "Speed", AnimationTransitionCompare::Less, 4.0f, 0.2f);
		}
		if (StateExists(*animation, "Run") && StateExists(*animation, "Idle") && !StateExists(*animation, "Walk"))
			AddTransition(*animation, "Run", "Idle", "Speed", AnimationTransitionCompare::Less, 0.15f, 0.2f);
		if (StateExists(*animation, "Idle") && StateExists(*animation, "Run") && !StateExists(*animation, "Walk"))
			AddTransition(*animation, "Idle", "Run", "Speed", AnimationTransitionCompare::Greater, 0.15f, 0.15f);
		if (StateExists(*animation, "Idle") && StateExists(*animation, "Crouch"))
		{
			AddTransition(*animation, "Idle", "Crouch", "Crouch", AnimationTransitionCompare::True, 0.0f, 0.15f);
			AddTransition(*animation, "Walk", "Crouch", "Crouch", AnimationTransitionCompare::True, 0.0f, 0.15f);
			AddTransition(*animation, "Run", "Crouch", "Crouch", AnimationTransitionCompare::True, 0.0f, 0.15f);
			AddTransition(*animation, "Crouch", "Idle", "Crouch", AnimationTransitionCompare::False, 0.0f, 0.15f);
		}
		if (StateExists(*animation, "Jump"))
		{
			AddTransition(*animation, "", "Jump", "Jump", AnimationTransitionCompare::Trigger, 0.0f, 0.08f);
			AddTransition(*animation, "Jump", StateExists(*animation, "Fall") ? "Fall" : "Idle",
				"Grounded", AnimationTransitionCompare::True, 0.0f, 0.15f);
		}
		if (StateExists(*animation, "Fall"))
		{
			AddTransition(*animation, "", "Fall", "Grounded", AnimationTransitionCompare::False, 0.0f, 0.15f);
			if (StateExists(*animation, "Land"))
			{
				AddTransition(*animation, "Fall", "Land", "Grounded", AnimationTransitionCompare::True, 0.0f, 0.1f);
				AddTransition(*animation, "Land", "Idle", "Speed", AnimationTransitionCompare::Less, 0.15f, 0.2f);
			}
			else
			{
				AddTransition(*animation, "Fall", "Idle", "Grounded", AnimationTransitionCompare::True, 0.0f, 0.2f);
				AddTransition(*animation, "Fall", "Walk", "Grounded", AnimationTransitionCompare::True, 0.0f, 0.2f);
			}
		}
		if (!animation->States.empty())
			animation->CurrentState = animation->States.front().Name;
		animation->Playing = true;
		animation->Time = 0.0f;
	}

	bool CharacterSetupEntity(Scene& scene, AssetRegistry& assets, EntityId entity, std::string& outReport,
		CharacterPreset preset)
	{
		outReport.clear();
		Registry& registry = scene.RegistryGet();
		if (!registry.Alive(entity))
		{
			outReport = "Select a rigged mesh entity first.";
			return false;
		}
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model || model->skeletonIds.empty())
		{
			outReport = "Entity has no rigged model/skeleton.";
			return false;
		}
		const AssetId skeletonId = model->skeletonIds.front();
		const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
		if (!skeleton)
		{
			outReport = "Skeleton asset is not loaded.";
			return false;
		}
		const int skeletonSlot = 0;

		// 1. Humanoid role detection.
		SkeletonAsset skeletonCopy = *skeleton;
		SkeletonHumanoidAutoDetect(skeletonCopy);
		assets.SkeletonSet(skeletonId, skeletonCopy);
		skeleton = assets.SkeletonTryGet(skeletonId);

		// 2. Fit controller capsule from the bind pose bounds.
		bool hadController = registry.TryGet<CharacterControllerComponent>(entity) != nullptr;
		auto* component = registry.TryGet<CharacterControllerComponent>(entity);
		if (!component)
			component = &registry.Emplace<CharacterControllerComponent>(entity);
		component->SkeletonSlot = skeletonSlot;
		std::vector<glm::mat4> bindWorlds;
		EvaluateSkeletonJointWorldMatrices(*skeleton, nullptr, 0.0f, nullptr, bindWorlds);
		if (!hadController && !bindWorlds.empty())
		{
			float minY = 1e9f;
			float maxY = -1e9f;
			for (const glm::mat4& world : bindWorlds)
			{
				const float y = world[3].y;
				minY = (std::min)(minY, y);
				maxY = (std::max)(maxY, y);
			}
			const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
			const float scaleY = glm::length(glm::vec3(entityWorld[1]));
			const float safeScaleY = scaleY > 0.0001f ? scaleY : 1.0f;
			if (maxY - minY > 0.2f)
			{
				component->Height = glm::clamp((maxY - minY) * safeScaleY, 0.6f, 4.0f);
				component->Radius = glm::clamp(component->Height * 0.18f, 0.2f, 0.6f);
				component->CenterOffset = minY * safeScaleY;
				component->CrouchHeight = component->Height * 0.62f;
				// Models authored around their center have their feet below the
				// entity origin. Keep the authored ground contact (the current
				// entity world Y) and lift the entity so the capsule stands on it.
				if (component->CenterOffset < -0.05f)
				{
					const glm::mat4 liftedWorld = glm::translate(glm::mat4(1.0f),
						glm::vec3(0.0f, -component->CenterOffset, 0.0f)) * entityWorld;
					glm::mat4 liftedLocal = liftedWorld;
					if (const auto* hierarchy = registry.TryGet<HierarchyComponent>(entity);
						hierarchy && hierarchy->Parent != InvalidEntityId)
					{
						liftedLocal = glm::inverse(EntityWorldTransformGet(scene, hierarchy->Parent)) * liftedWorld;
					}
					if (auto* transform = registry.TryGet<TransformComponent>(entity))
						transform->Position = glm::vec3(liftedLocal[3]);
				}
			}
		}
		DetectCharacterModelForwardOffset(scene, assets, entity, *component);
		if (!hadController)
		{
			if (preset == CharacterPreset::TopDown)
			{
				component->CameraRelative = true;
				component->FacingMode = CharacterFacingMode::Movement;
			}
			else if (preset == CharacterPreset::SideScroller)
			{
				component->CameraRelative = false;
				component->FacingMode = CharacterFacingMode::None;
			}
			else
			{
				component->CameraRelative = true;
				component->FacingMode = CharacterFacingMode::Movement;
			}
		}

		// 3. Default input actions.
		InputSystemGet().ActionsEnsureDefaults();

		// 4. Auto foot IK: create independent root control bones + Two Bone solvers.
		component->FootIkEntries.clear();
		const auto setupFoot = [&](int footBone, int upperLegBone, const char* side) {
			if (footBone < 0 || footBone >= static_cast<int>(skeleton->joints.size()))
				return;
			const std::string footName = skeleton->joints[static_cast<std::size_t>(footBone)].name;
			std::string controlName = std::string("IK_Foot_") + side;
			int controlBone = -1;
			for (int i = 0; i < static_cast<int>(skeleton->joints.size()); ++i)
			{
				if (skeleton->joints[static_cast<std::size_t>(i)].name == controlName)
				{
					controlBone = i;
					break;
				}
			}
			// Reuse an existing solver targeting a control if one was authored.
			const SkeletonAsset* live = assets.SkeletonTryGet(skeletonId);
			for (const SkeletonIkSolver& solver : live->ikSolvers)
			{
				if (solver.endBone == footBone && solver.targetBone >= 0 &&
					solver.targetBone < static_cast<int>(live->joints.size()) &&
					live->joints[static_cast<std::size_t>(solver.targetBone)].control)
				{
					controlBone = solver.targetBone;
					controlName = live->joints[static_cast<std::size_t>(controlBone)].name;
					break;
				}
			}
			if (controlBone < 0)
			{
				const glm::vec3 footPosition = footBone < static_cast<int>(bindWorlds.size())
					? glm::vec3(bindWorlds[static_cast<std::size_t>(footBone)][3]) : glm::vec3(0.0f);
				controlBone = assets.SkeletonControlBoneAdd(skeletonId, controlName, -1,
					glm::translate(glm::mat4(1.0f), footPosition));
				if (controlBone < 0)
					return;
				SkeletonAsset edited = *assets.SkeletonTryGet(skeletonId);
				SkeletonJoint& controlJoint = edited.joints[static_cast<std::size_t>(controlBone)];
				controlJoint.controlShape = SkeletonControlShape::Diamond;
				controlJoint.controlColor = glm::vec3(1.0f, 0.72f, 0.2f);
				controlJoint.controlSize = 0.1f;
				assets.SkeletonSet(skeletonId, edited);
			}
			live = assets.SkeletonTryGet(skeletonId);
			bool hasSolver = false;
			for (const SkeletonIkSolver& solver : live->ikSolvers)
			{
				if (solver.endBone == footBone && solver.targetBone == controlBone)
				{
					hasSolver = true;
					break;
				}
			}
			if (!hasSolver)
			{
				SkeletonIkSolver solver;
				solver.name = std::string("Foot IK ") + side;
				solver.type = SkeletonIkType::TwoBone;
				solver.endBone = footBone;
				solver.targetBone = controlBone;
				solver.chainRootBone = upperLegBone;
				solver.chainLength = 2;
				solver.iterations = 16;
				solver.poleBone = -1;
				solver.poleVector = glm::vec3(0.0f, 0.0f, 1.0f);
				solver.weight = 1.0f;
				solver.stretch = false;
				solver.enabled = true;
				assets.SkeletonIkSolverAdd(skeletonId, solver);
			}
			CharacterFootIkConfig footConfig;
			footConfig.Name = std::string(side) == "L" ? "Left Foot" : "Right Foot";
			footConfig.Enabled = true;
			footConfig.FootBone = footName;
			footConfig.ControlBone = controlName;
			if (upperLegBone >= 0 && upperLegBone < static_cast<int>(live->joints.size()))
				footConfig.ChainRootBone = live->joints[static_cast<std::size_t>(upperLegBone)].name;
			footConfig.RaycastDistance = 1.5f;
			footConfig.GroundOffset = 0.0f;
			footConfig.Weight = 1.0f;
			component->FootIkEntries.push_back(std::move(footConfig));
			component->FootIkEnabled = true;
			outReport += std::string("Foot IK ") + side + " -> " + controlName + "; ";
		};
		skeleton = assets.SkeletonTryGet(skeletonId);
		const SkeletonHumanoidProfile profile = skeleton->humanoid;
		setupFoot(profile.leftFoot, profile.leftUpperLeg, "L");
		setupFoot(profile.rightFoot, profile.rightUpperLeg, "R");

		// 5. Heuristic locomotion state machine from clip names.
		CharacterAnimationPresetApply(scene, assets, entity, skeletonSlot);

		// 6. Follow camera: reuse one already targeting this character, otherwise
		// create a dedicated primary camera. Never repurpose an unrelated scene camera.
		const bool hadFollow = CharacterFollowCameraFind(scene, entity) != nullptr;
		FollowCameraComponent* follow = CharacterFollowCameraEnsure(scene, entity);
		if (follow)
		{
			if (!hadFollow)
			{
				if (preset == CharacterPreset::TopDown)
				{
					follow->Distance = (std::max)(follow->Distance, 10.0f);
					follow->Pitch = 55.0f;
				}
				else if (preset == CharacterPreset::SideScroller)
				{
					follow->Distance = (std::max)(follow->Distance, 8.0f);
					follow->Pitch = 8.0f;
				}
			}
			else if (preset == CharacterPreset::TopDown)
				follow->Pitch = 55.0f;
			else if (preset == CharacterPreset::SideScroller)
				follow->Pitch = 8.0f;
		}

		outReport += "Humanoid profile assigned; controller fitted (" +
			std::to_string(component->Radius) + "m x " + std::to_string(component->Height) +
			"m); input actions ready; locomotion preset applied; follow camera linked.";
		RUNE_INFO("Character setup: {}", outReport);
		return true;
	}
}
