#include "Scene.h"
#include "../Components.h"
#include "Physics/PhysicsColliderUtils.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <functional>
#include <iomanip>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace Rune
{
	namespace
	{
		struct LoadedEntity
		{
			EntityId SavedId = InvalidEntityId;
			EntityId SavedParent = InvalidEntityId;
			NameComponent Name;
			TransformComponent Transform;
			bool HasTransform = false;
			std::optional<CameraComponent> Camera;
			std::optional<FollowCameraComponent> FollowCamera;
			std::optional<CharacterControllerComponent> Character;
			std::optional<LightComponent> Light;
			std::optional<MeshComponent> Mesh;
			std::optional<AnimationComponent> Animation;
			std::vector<AssetId> Scripts;
			std::vector<std::string> Behaviors;
			std::optional<SocketAttachmentComponent> SocketAttachment;
			std::optional<RigidBodyComponent> Physics;
		};

		struct PendingLegacyConstraint
		{
			std::size_t EntityIndex = 0;
			std::size_t ConstraintIndex = 0;
			EntityId BodyAEntity = InvalidEntityId;
			int BodyACollider = -1;
			EntityId BodyBEntity = InvalidEntityId;
			int BodyBCollider = -1;
		};
	}
	EntityId Scene::CreateEntity(const std::string& name, EntityId parent)
	{
		const EntityId entity = m_Registry.Create();
		m_Registry.Emplace<NameComponent>(entity, NameComponent{ name });
		m_Registry.Emplace<TransformComponent>(entity);
		m_Registry.Emplace<HierarchyComponent>(entity);

		if (parent != InvalidEntityId && m_Registry.Alive(parent))
		{
			if (auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(parent))
			{
				m_Registry.TryGet<HierarchyComponent>(entity)->Parent = parent;
				parentHierarchy->Children.push_back(entity);
				return entity;
			}
		}

		m_Roots.push_back(entity);
		return entity;
	}

	void Scene::DestroyEntity(EntityId entity)
	{
		if (!m_Registry.Alive(entity))
			return;

		if (auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity))
		{
			const std::vector<EntityId> children = hierarchy->Children;
			for (const EntityId child : children)
				DestroyEntity(child);
		}

		DetachFromParent(entity);
		m_Registry.Destroy(entity);
	}

	bool Scene::CanSetParent(EntityId child, EntityId parent) const
	{
		if (child == parent || !m_Registry.Alive(child) || !m_Registry.Has<HierarchyComponent>(child))
			return false;

		const auto* childHierarchy = m_Registry.TryGet<HierarchyComponent>(child);
		if (parent == InvalidEntityId)
			return childHierarchy && childHierarchy->Parent != InvalidEntityId;
		if (!m_Registry.Alive(parent) || !m_Registry.Has<HierarchyComponent>(parent))
			return false;
		if (childHierarchy && childHierarchy->Parent == parent)
			return false;
		return !IsDescendant(parent, child);
	}

	bool Scene::SetParent(EntityId child, EntityId parent)
	{
		if (!CanSetParent(child, parent))
			return false;

		DetachFromParent(child);
		auto* childHierarchy = m_Registry.TryGet<HierarchyComponent>(child);
		if (parent != InvalidEntityId)
		{
			auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(parent);
			childHierarchy->Parent = parent;
			parentHierarchy->Children.push_back(child);
			return true;
		}

		m_Roots.push_back(child);
		return true;
	}

	void Scene::Clear()
	{
		m_Registry.Clear();
		m_Roots.clear();
	}

	EntityId Scene::FindByName(std::string_view name) const
	{
		EntityId result = InvalidEntityId;
		m_Registry.EachEntity([&](EntityId entity) {
			if (result != InvalidEntityId)
				return;
			const auto* nameComponent = m_Registry.TryGet<NameComponent>(entity);
			if (nameComponent && nameComponent->Name == name)
				result = entity;
		});
		return result;
	}

	std::string Scene::SaveToString() const
	{
		std::ostringstream out;
		out << "RuneScene 1\n";
		m_Registry.EachEntity([&](EntityId entity) {
			const auto* name = m_Registry.TryGet<NameComponent>(entity);
			const auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity);
			const EntityId parent = hierarchy ? hierarchy->Parent : InvalidEntityId;
			out << "entity " << entity << ' ' << parent << ' '
				<< std::quoted(name ? name->Name : std::string("Entity")) << '\n';

			if (const auto* transform = m_Registry.TryGet<TransformComponent>(entity))
			{
				out << "transform " << entity;
				out << ' ' << transform->Position.x << ' ' << transform->Position.y << ' ' << transform->Position.z;
				out << ' ' << transform->Rotation.x << ' ' << transform->Rotation.y << ' ' << transform->Rotation.z;
				out << ' ' << transform->Scale.x << ' ' << transform->Scale.y << ' ' << transform->Scale.z << '\n';
			}
			if (const auto* camera = m_Registry.TryGet<CameraComponent>(entity))
				out << "camera " << entity << ' ' << camera->FieldOfView << ' ' << camera->NearClip << ' '
					<< camera->FarClip << ' ' << (camera->Primary ? 1 : 0) << '\n';
			if (const auto* follow = m_Registry.TryGet<FollowCameraComponent>(entity))
			{
				out << "followcamera " << entity << ' ' << follow->Target << ' ' << std::quoted(follow->ActionLook) << ' '
					<< follow->Distance << ' ' << follow->PivotHeight << ' ' << follow->HeightOffset << ' '
					<< follow->Sensitivity << ' ' << follow->MinPitch << ' ' << follow->MaxPitch << ' '
					<< follow->CollisionRadius << ' ' << follow->Lag << ' ' << (follow->Collision ? 1 : 0) << ' '
					<< (follow->Enabled ? 1 : 0) << ' '
					<< follow->Offset.x << ' ' << follow->Offset.y << ' ' << follow->Offset.z << ' '
					<< follow->Yaw << ' ' << follow->Pitch << '\n';
				out << "followcamera2 " << entity << ' '
					<< static_cast<int>(follow->Mode) << ' ' << follow->LockTarget << ' '
					<< std::quoted(follow->ActionAim) << ' '
					<< follow->ShoulderOffset << ' ' << follow->AimDistanceScale << ' '
					<< follow->BaseFov << ' ' << follow->AimFov << ' ' << follow->Fov << ' '
					<< follow->CollisionLayer << ' ' << follow->CollisionMask << ' '
					<< follow->ShakeAmplitude << ' ' << follow->ShakeFrequency << '\n';
			}
			if (const auto* character = m_Registry.TryGet<CharacterControllerComponent>(entity))
			{
				const FollowCameraComponent* linkedFollow = nullptr;
				m_Registry.EachEntity([&](EntityId candidate) {
					if (linkedFollow)
						return;
					const auto* follow = m_Registry.TryGet<FollowCameraComponent>(candidate);
					if (follow && follow->Target == entity)
						linkedFollow = follow;
				});
				out << "character " << entity << ' '
					<< (character->Enabled ? 1 : 0) << ' '
					<< character->Radius << ' ' << character->Height << ' ' << character->CenterOffset << ' '
					<< character->Mass << ' ' << character->GravityScale << ' ' << character->MaxSlopeDegrees << ' '
					<< character->StepHeight << ' ' << character->SnapToGround << ' ' << character->SkinWidth << ' '
					<< character->CollisionLayer << ' ' << character->CollisionMask << ' '
					<< character->WalkSpeed << ' ' << character->RunSpeed << ' ' << character->SprintSpeed << ' '
					<< character->CrouchSpeed << ' ' << character->CrouchHeight << ' '
					<< character->Acceleration << ' ' << character->Deceleration << ' ' << character->AirControl << ' '
					<< character->RotationSpeed << ' '
					// Legacy-compatible rotation pair: [0]=Movement, [1]=Camera.
					<< (character->FacingMode == CharacterFacingMode::Movement ? 1 : 0) << ' '
					<< (character->FacingMode == CharacterFacingMode::Camera ? 1 : 0) << ' '
					<< character->JumpVelocity << ' ' << character->MaxJumpCount << ' '
					<< character->CoyoteTime << ' ' << character->JumpBuffer << ' ' << character->PushStrength << ' '
					<< (character->EnableRootMotion ? 1 : 0) << ' ' << character->RootMotionScale << ' '
					<< (character->UseInput ? 1 : 0) << ' ' << (character->CameraRelative ? 1 : 0) << ' '
					<< character->SkeletonSlot << ' ' << (character->DriveAnimationParameters ? 1 : 0) << ' '
					<< (character->FootIkEnabled ? 1 : 0) << ' '
					// Legacy camera columns are ignored on load; FollowCameraComponent is authoritative.
					<< (linkedFollow ? 1 : 0) << ' '
					<< (linkedFollow ? linkedFollow->Distance : 0.0f) << ' '
					<< (linkedFollow ? linkedFollow->PivotHeight : 0.0f) << ' '
					<< (linkedFollow && linkedFollow->Collision ? 1 : 0) << '\n';
				out << "characterforward " << entity << ' '
					<< character->ModelForwardYawOffsetDegrees << ' '
					<< (character->ModelForwardOffsetAssigned ? 1 : 0) << '\n';
				out << "characterstrings " << entity << ' '
					<< std::quoted(character->ActionMove) << ' '
					<< std::quoted(linkedFollow ? linkedFollow->ActionLook : std::string("Look")) << ' '
					<< std::quoted(character->ActionJump) << ' ' << std::quoted(character->ActionSprint) << ' '
					<< std::quoted(character->ActionCrouch) << ' '
					<< std::quoted(character->ParamSpeed) << ' ' << std::quoted(character->ParamGrounded) << ' '
					<< std::quoted(character->ParamVerticalVelocity) << ' ' << std::quoted(character->ParamJump) << ' '
					<< std::quoted(character->ParamCrouch) << ' '
					<< std::quoted(character->ParamMoveX) << ' ' << std::quoted(character->ParamMoveY) << '\n';
				out << "characterstrings2 " << entity << ' '
					<< std::quoted(character->ActionSlide) << ' '
					<< std::quoted(character->ActionDropThrough) << ' '
					<< std::quoted(character->ActionInteract) << '\n';
				out << "character2 " << entity << ' '
					<< static_cast<int>(character->Shape) << ' '
					<< character->BoxHalfExtents.x << ' ' << character->BoxHalfExtents.y << ' ' << character->BoxHalfExtents.z << ' '
					<< static_cast<int>(character->MovementMode) << ' '
					<< character->LadderSpeed << ' ' << character->SwimSpeed << ' ' << character->FlySpeed << ' '
					<< character->SlideSpeed << ' ' << character->SlideDeceleration << ' '
					<< (character->VariableJumpHeight ? 1 : 0) << ' ' << character->JumpReleaseGravityMultiplier << ' '
					<< character->InteractionDistance << '\n';
				const auto writeFoot = [&](int side, const CharacterFootIkConfig& foot) {
					out << "characterfoot " << entity << ' ' << side << ' '
						<< (foot.Enabled ? 1 : 0) << ' '
						<< std::quoted(foot.FootBone) << ' ' << std::quoted(foot.ControlBone) << ' '
						<< std::quoted(foot.ChainRootBone) << ' '
						<< foot.RaycastDistance << ' ' << foot.GroundOffset << ' ' << foot.Weight << '\n';
				};
				const CharacterFootIkConfig defaultFoot;
				writeFoot(0, character->FootIkEntries.size() > 0 ? character->FootIkEntries[0] : defaultFoot);
				writeFoot(1, character->FootIkEntries.size() > 1 ? character->FootIkEntries[1] : defaultFoot);
				out << "characterfoot2 " << entity << ' '
					<< ((character->FootIkEntries.size() > 0 && character->FootIkEntries[0].AlignToGround) ? 1 : 0) << ' '
					<< ((character->FootIkEntries.size() > 1 && character->FootIkEntries[1].AlignToGround) ? 1 : 0) << '\n';
				for (std::size_t footIndex = 0; footIndex < character->FootIkEntries.size(); ++footIndex)
				{
					const CharacterFootIkConfig& foot = character->FootIkEntries[footIndex];
					out << "characterfoot3 " << entity << ' ' << footIndex << ' '
						<< (foot.Enabled ? 1 : 0) << ' ' << (foot.AlignToGround ? 1 : 0) << ' '
						<< foot.RaycastDistance << ' ' << foot.GroundOffset << ' ' << foot.Weight << ' '
						<< std::quoted(foot.Name) << ' ' << std::quoted(foot.FootBone) << ' '
						<< std::quoted(foot.ControlBone) << ' ' << std::quoted(foot.ChainRootBone) << '\n';
				}
			}
			if (const auto* light = m_Registry.TryGet<LightComponent>(entity))
				out << "light " << entity << ' ' << light->Direction.x << ' ' << light->Direction.y << ' '
					<< light->Direction.z << ' ' << light->Color.x << ' ' << light->Color.y << ' ' << light->Color.z
					<< ' ' << light->Intensity << '\n';
			if (const auto* mesh = m_Registry.TryGet<MeshComponent>(entity))
			{
				out << "mesh " << entity << ' ' << mesh->Model << ' ' << (mesh->Visible ? 1 : 0) << '\n';
				for (const MaterialOverride& materialOverride : mesh->MaterialOverrides)
				{
					if (materialOverride.Material == INVALID_ASSET_ID)
						continue;
					const MaterialAsset& value = materialOverride.Value;
					out << "material " << entity << ' ' << materialOverride.Material << ' '
						<< value.baseColorFactor.x << ' ' << value.baseColorFactor.y << ' '
						<< value.baseColorFactor.z << ' ' << value.baseColorFactor.w << ' '
						<< value.metallicFactor << ' ' << value.roughnessFactor << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::BaseColor)] << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::MetallicRoughness)] << ' '
						<< value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Normal)] << ' '
						<< std::quoted(value.name) << ' '
						<< static_cast<int>(value.alphaMode) << ' ' << value.alphaCutoff << ' '
						<< (value.doubleSided ? 1 : 0) << ' '
						<< value.specularFactor << ' '
						<< value.specularColorFactor.x << ' ' << value.specularColorFactor.y << ' ' << value.specularColorFactor.z << ' '
						<< value.anisotropyFactor << ' ' << value.anisotropyRotation << ' '
						<< value.sheenColorFactor.x << ' ' << value.sheenColorFactor.y << ' ' << value.sheenColorFactor.z << ' '
						<< value.sheenRoughnessFactor << ' '
						<< value.clearcoatFactor << ' ' << value.clearcoatRoughnessFactor << ' '
						<< value.subsurfaceFactor << ' ' << value.transmissionFactor << ' '
						<< value.ior << ' ' << value.thicknessFactor << ' '
						<< value.attenuationColor.x << ' ' << value.attenuationColor.y << ' ' << value.attenuationColor.z << ' '
						<< value.attenuationDistance << ' '
						<< value.emissiveFactor.x << ' ' << value.emissiveFactor.y << ' ' << value.emissiveFactor.z << ' '
						<< value.emissiveStrength << ' ' << value.occlusionStrength << ' ' << value.normalScale << ' '
						<< value.iridescenceFactor << ' ' << value.iridescenceIor << ' '
						<< value.iridescenceThicknessMin << ' ' << value.iridescenceThicknessMax << ' '
						<< value.dispersion << ' ' << (value.unlit ? 1 : 0) << ' '
						<< value.diffuseTransmissionColorFactor.x << ' ' << value.diffuseTransmissionColorFactor.y << ' '
						<< value.diffuseTransmissionColorFactor.z;
					for (std::size_t slot = 3; slot < MaterialTextureCount; ++slot)
						out << ' ' << value.TextureIds[slot];
					for (const MaterialUvTransform& uv : value.TextureTransforms)
						out << ' ' << uv.Offset.x << ' ' << uv.Offset.y << ' ' << uv.Scale.x << ' ' << uv.Scale.y
							<< ' ' << uv.Rotation << ' ' << static_cast<int>(uv.TexCoord);
					out << '\n';
				}
			}
			if (const auto* animation = m_Registry.TryGet<AnimationComponent>(entity))
			{
				out << "animation " << entity << ' ' << animation->Animation << ' '
					<< animation->Time << ' ' << animation->Speed << ' '
					<< (animation->Loop ? 1 : 0) << ' ' << (animation->Playing ? 1 : 0) << '\n';
				if (!animation->CurrentState.empty())
					out << "animcurrent " << entity << ' ' << std::quoted(animation->CurrentState) << '\n';
				for (const AnimationParameter& parameter : animation->Parameters)
				{
					out << "animparam " << entity << ' ' << std::quoted(parameter.Name) << ' '
						<< static_cast<int>(parameter.Type) << ' ' << parameter.Value << ' '
						<< parameter.DefaultValue << '\n';
				}
				for (std::size_t stateIndex = 0; stateIndex < animation->States.size(); ++stateIndex)
				{
					const AnimationState& state = animation->States[stateIndex];
					out << "animstate " << entity << ' ' << std::quoted(state.Name) << ' '
						<< state.Clip << ' ' << state.SecondClip << ' ' << std::quoted(state.BlendParameter) << ' '
						<< (state.Loop ? 1 : 0) << ' ' << state.Speed << ' '
						<< (state.RootMotion ? 1 : 0) << ' ' << (state.BindPose ? 1 : 0) << ' '
						<< state.Events.size();
					for (const AnimationStateEvent& event : state.Events)
						out << ' ' << event.Time << ' ' << std::quoted(event.Name);
					out << '\n';
					out << "animstate2 " << entity << ' ' << stateIndex << ' '
						<< state.ThirdClip << ' ' << state.FourthClip << ' '
						<< std::quoted(state.BlendParameterY) << ' ' << std::quoted(state.SpeedParameter) << ' '
						<< static_cast<int>(state.RootMotionMode) << ' '
						<< (state.RootMotionLockRotation ? 1 : 0) << ' '
						<< state.GraphX << ' ' << state.GraphY << '\n';
					for (std::size_t eventIndex = 0; eventIndex < state.Events.size(); ++eventIndex)
					{
						const AnimationStateEvent& event = state.Events[eventIndex];
						out << "animevent2 " << entity << ' ' << stateIndex << ' ' << eventIndex << ' '
							<< std::quoted(event.Payload) << '\n';
						out << "animevent3 " << entity << ' ' << stateIndex << ' ' << eventIndex << ' '
							<< static_cast<int>(event.PayloadType) << ' ' << event.Priority << ' '
							<< (event.Enabled ? 1 : 0) << '\n';
					}
					for (std::size_t nodeIndex = 0; nodeIndex < state.BlendNodes.size(); ++nodeIndex)
					{
						const AnimationBlendNode& node = state.BlendNodes[nodeIndex];
						out << "animblend " << entity << ' ' << stateIndex << ' ' << nodeIndex << ' '
							<< std::quoted(node.Name) << ' ' << node.Clip << ' '
							<< node.X << ' ' << node.Y << ' ' << node.GraphX << ' ' << node.GraphY << '\n';
					}
				}
				for (std::size_t transitionIndex = 0; transitionIndex < animation->Transitions.size(); ++transitionIndex)
				{
					const AnimationTransition& transition = animation->Transitions[transitionIndex];
					out << "animtransition " << entity << ' '
						<< std::quoted(transition.FromState) << ' ' << std::quoted(transition.ToState) << ' '
						<< std::quoted(transition.Parameter) << ' '
						<< static_cast<int>(transition.Compare) << ' '
						<< transition.Threshold << ' ' << transition.Duration << '\n';
					out << "animtransition2 " << entity << ' ' << transitionIndex << ' '
						<< (transition.AllConditions ? 1 : 0) << ' '
						<< transition.ExitTime << ' ' << transition.Offset << ' '
						<< static_cast<int>(transition.Interrupt) << ' '
						<< static_cast<int>(transition.Easing) << ' '
						<< transition.Conditions.size();
					for (const AnimationTransitionCondition& condition : transition.Conditions)
					{
						out << ' ' << std::quoted(condition.Parameter) << ' '
							<< static_cast<int>(condition.Compare) << ' '
							<< condition.Threshold;
					}
					out << '\n';
				}
				for (std::size_t definitionIndex = 0; definitionIndex < animation->EventDefinitions.size(); ++definitionIndex)
				{
					const AnimationEventDefinition& definition = animation->EventDefinitions[definitionIndex];
					out << "animeventdef " << entity << ' ' << definitionIndex << ' '
						<< static_cast<int>(definition.PayloadType) << ' ' << definition.Priority << ' '
						<< (definition.Enabled ? 1 : 0) << ' ' << definition.GraphX << ' ' << definition.GraphY << ' '
						<< std::quoted(definition.Name) << ' ' << std::quoted(definition.DefaultPayload) << ' '
						<< std::quoted(definition.Description) << '\n';
				}
				for (std::size_t bindingIndex = 0; bindingIndex < animation->EventBindings.size(); ++bindingIndex)
				{
					const AnimationEventBinding& binding = animation->EventBindings[bindingIndex];
					out << "animeventlink " << entity << ' ' << bindingIndex << ' '
						<< static_cast<int>(binding.Source) << ' ' << (binding.Enabled ? 1 : 0) << ' '
						<< std::quoted(binding.SourceState) << ' ' << binding.TransitionIndex << ' '
						<< binding.Time << ' ' << (binding.UseCondition ? 1 : 0) << ' '
						<< static_cast<int>(binding.ConditionCompare) << ' ' << binding.ConditionThreshold << ' '
						<< (binding.UsePayloadOverride ? 1 : 0) << ' ' << std::quoted(binding.Event) << ' '
						<< std::quoted(binding.ConditionParameter) << ' ' << std::quoted(binding.PayloadOverride) << '\n';
				}
				out << "animeventgraph " << entity << ' ' << animation->EventGraphPanX << ' '
					<< animation->EventGraphPanY << ' ' << animation->EventGraphZoom << '\n';
				for (std::size_t layerIndex = 0; layerIndex < animation->Layers.size(); ++layerIndex)
				{
					const AnimationLayer& layer = animation->Layers[layerIndex];
					out << "animlayer " << entity << ' ' << std::quoted(layer.Name) << ' '
						<< layer.Clip << ' ' << std::quoted(layer.BlendParameter) << ' '
						<< layer.Weight << ' ' << (layer.Additive ? 1 : 0) << ' '
						<< (layer.Enabled ? 1 : 0) << '\n';
					out << "animlayer2 " << entity << ' ' << layerIndex << ' '
						<< layer.MaskRootBone << ' ' << layer.MaskDepth << '\n';
					if (!layer.BoneMask.empty())
					{
						out << "animlayer3 " << entity << ' ' << layerIndex << ' '
							<< layer.BoneMask.size();
						for (const std::uint8_t mask : layer.BoneMask)
							out << ' ' << static_cast<int>(mask);
						out << '\n';
					}
				}
			}
			if (const auto* attachment = m_Registry.TryGet<SocketAttachmentComponent>(entity))
			{
				out << "socketattach " << entity << ' ' << attachment->Target << ' '
					<< attachment->SkeletonSlot << ' ' << std::quoted(attachment->Socket) << ' '
					<< attachment->OffsetPosition.x << ' ' << attachment->OffsetPosition.y << ' ' << attachment->OffsetPosition.z << ' '
					<< attachment->OffsetRotation.x << ' ' << attachment->OffsetRotation.y << ' ' << attachment->OffsetRotation.z << ' '
					<< attachment->OffsetScale.x << ' ' << attachment->OffsetScale.y << ' ' << attachment->OffsetScale.z << '\n';
			}
			if (const auto* scripts = m_Registry.TryGet<ScriptComponent>(entity))
			{
				for (const AssetId scriptId : scripts->Scripts)
				{
					if (scriptId != INVALID_ASSET_ID)
						out << "script " << entity << ' ' << scriptId << '\n';
				}
				for (const std::string& behavior : scripts->Behaviors)
					out << "behavior " << entity << ' ' << std::quoted(behavior) << '\n';
			}
			if (const auto* body = m_Registry.TryGet<RigidBodyComponent>(entity))
			{
				out << "rigidbody " << entity << ' '
					<< static_cast<int>(body->Motion) << ' '
					<< body->Mass << ' ' << body->Friction << ' ' << body->Restitution << ' '
					<< body->GravityScale << ' ' << (body->Enabled ? 1 : 0) << ' '
					<< body->CollisionLayer << ' ' << body->CollisionMask << '\n';
				out << "rigidbody2 " << entity << ' '
					<< (body->OneWayPlatform ? 1 : 0) << ' '
					<< std::quoted(body->SurfaceName) << '\n';
				for (const PhysicsSolver& solver : body->Solvers)
				{
					out << "solver " << entity << ' ' << std::quoted(solver.Name) << ' '
						<< static_cast<int>(solver.Type) << ' '
						<< solver.SkeletonSlot << ' ' << solver.RootBone << ' ' << solver.Depth << ' '
						<< (solver.IncludeControlBones ? 1 : 0) << ' '
						<< (solver.Enabled ? 1 : 0) << ' '
						<< solver.GravityScale << ' ' << solver.LinearDamping << ' ' << solver.AngularDamping << ' '
						<< solver.DriveStrength << ' ' << solver.DriveDamping << ' ' << solver.MaxDriveForce << '\n';
					for (const PhysicsBoneOverride& boneOverride : solver.BoneOverrides)
					{
						out << "solverbone " << entity << ' ' << std::quoted(solver.Name) << ' '
							<< boneOverride.SkeletonSlot << ' ' << boneOverride.BoneIndex << ' '
							<< boneOverride.MassScale << ' ' << boneOverride.GravityScale << ' '
							<< boneOverride.LinearDamping << ' ' << boneOverride.AngularDamping << ' '
							<< boneOverride.DriveStrengthScale << ' '
							<< (boneOverride.CollisionEnabled ? 1 : 0) << ' '
							<< boneOverride.CollisionLayer << ' ' << boneOverride.CollisionMask << '\n';
					}
				}
				for (const ColliderData& collider : body->Colliders)
				{
					out << "collider " << entity << ' ' << std::quoted(collider.Name) << ' '
						<< static_cast<int>(collider.Target) << ' '
						<< collider.SkeletonSlot << ' ' << collider.BoneIndex << ' '
						<< static_cast<int>(collider.Shape) << ' '
						<< collider.ShapeSize.x << ' ' << collider.ShapeSize.y << ' ' << collider.ShapeSize.z << ' '
						<< collider.Radius << ' ' << collider.Height << ' '
						<< collider.LocalPosition.x << ' ' << collider.LocalPosition.y << ' ' << collider.LocalPosition.z << ' '
						<< collider.LocalRotation.x << ' ' << collider.LocalRotation.y << ' ' << collider.LocalRotation.z << ' '
						<< (collider.Enabled ? 1 : 0) << ' '
						<< collider.HullPoints.size();
					for (const glm::vec3& point : collider.HullPoints)
						out << ' ' << point.x << ' ' << point.y << ' ' << point.z;
					out << ' ' << (collider.IsSensor ? 1 : 0) << ' '
						<< collider.CollisionLayer << ' ' << collider.CollisionMask << '\n';
				}
				for (const PhysicsConstraint& constraint : body->Constraints)
				{
					// Legacy bodyACollider/bodyBCollider fields are written as -1;
					// endpoint targets are the trailing skeletonSlot/boneIndex pairs.
					out << "constraint " << entity << ' ' << std::quoted(constraint.Name) << ' '
						<< static_cast<int>(constraint.Type) << ' '
						<< constraint.BodyA.Entity << " -1 "
						<< constraint.BodyB.Entity << " -1 "
						<< constraint.LocalAnchorA.x << ' ' << constraint.LocalAnchorA.y << ' ' << constraint.LocalAnchorA.z << ' '
						<< constraint.LocalAnchorB.x << ' ' << constraint.LocalAnchorB.y << ' ' << constraint.LocalAnchorB.z << ' '
						<< constraint.Axis.x << ' ' << constraint.Axis.y << ' ' << constraint.Axis.z << ' '
						<< constraint.LimitsMin << ' ' << constraint.LimitsMax << ' '
						<< constraint.ConeAngle << ' ' << constraint.Friction << ' ' << constraint.Priority << ' '
						<< (constraint.Enabled ? 1 : 0) << ' '
						<< constraint.BodyA.SkeletonSlot << ' ' << constraint.BodyA.BoneIndex << ' '
						<< constraint.BodyB.SkeletonSlot << ' ' << constraint.BodyB.BoneIndex << ' '
						<< (constraint.CollideConnected ? 1 : 0) << ' '
						<< (constraint.MotorEnabled ? 1 : 0) << ' '
						<< constraint.MotorFrequency << ' ' << constraint.MotorDamping << ' '
						<< constraint.MotorTarget << ' ' << constraint.MotorMaxForce << '\n';
				}
			}
		});
		return out.str();
	}

	bool Scene::SaveToFile(const std::filesystem::path& path) const
	{
		std::ofstream out(path, std::ios::binary);
		if (!out)
			return false;

		const std::string data = SaveToString();
		out.write(data.data(), static_cast<std::streamsize>(data.size()));
		return out.good();
	}

	bool Scene::LoadFromFile(const std::filesystem::path& path)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
			return false;

		std::ostringstream buffer;
		buffer << in.rdbuf();
		if (!in.good() && !in.eof())
			return false;

		return LoadFromString(buffer.str());
	}

	bool Scene::LoadFromString(std::string_view data, std::unordered_map<EntityId, EntityId>* remap)
	{
		std::istringstream in{ std::string(data) };

		std::string line;
		if (!std::getline(in, line))
			return false;

		{
			std::istringstream header(line);
			std::string magic;
			int version = 0;
			if (!(header >> magic >> version) || magic != "RuneScene" || version != 1)
				return false;
		}

		std::vector<LoadedEntity> entities;
		std::unordered_map<EntityId, std::size_t> indexById;
		std::vector<PendingLegacyConstraint> legacyConstraints;

		while (std::getline(in, line))
		{
			if (line.empty())
				continue;

			std::istringstream stream(line);
			std::string token;
			if (!(stream >> token))
				continue;

			if (token == "entity")
			{
				EntityId savedId = InvalidEntityId;
				EntityId savedParent = InvalidEntityId;
				std::string name;
				if (!(stream >> savedId >> savedParent >> std::quoted(name)))
					return false;
				if (indexById.contains(savedId))
					return false;

				LoadedEntity entity;
				entity.SavedId = savedId;
				entity.SavedParent = savedParent;
				entity.Name.Name = name;
				indexById.emplace(savedId, entities.size());
				entities.push_back(std::move(entity));
			}
			else if (token == "transform")
			{
				EntityId savedId = InvalidEntityId;
				TransformComponent transform;
				if (!(stream >> savedId
					>> transform.Position.x >> transform.Position.y >> transform.Position.z
					>> transform.Rotation.x >> transform.Rotation.y >> transform.Rotation.z
					>> transform.Scale.x >> transform.Scale.y >> transform.Scale.z))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Transform = transform;
				entities[it->second].HasTransform = true;
			}
			else if (token == "camera")
			{
				EntityId savedId = InvalidEntityId;
				CameraComponent camera;
				int primary = 0;
				if (!(stream >> savedId >> camera.FieldOfView >> camera.NearClip >> camera.FarClip >> primary))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				camera.Primary = primary != 0;
				entities[it->second].Camera = camera;
			}
			else if (token == "followcamera")
			{
				EntityId savedId = InvalidEntityId;
				FollowCameraComponent follow;
				int collision = 1;
				int enabled = 1;
				if (!(stream >> savedId >> follow.Target >> std::quoted(follow.ActionLook)
					>> follow.Distance >> follow.PivotHeight >> follow.HeightOffset
					>> follow.Sensitivity >> follow.MinPitch >> follow.MaxPitch
					>> follow.CollisionRadius >> follow.Lag >> collision >> enabled
					>> follow.Offset.x >> follow.Offset.y >> follow.Offset.z
					>> follow.Yaw >> follow.Pitch))
					return false;
				follow.Collision = collision != 0;
				follow.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].FollowCamera = follow;
			}
			else if (token == "followcamera2")
			{
				EntityId savedId = InvalidEntityId;
				FollowCameraComponent patch;
				int mode = 0;
				if (!(stream >> savedId >> mode >> patch.LockTarget >> std::quoted(patch.ActionAim)
					>> patch.ShoulderOffset >> patch.AimDistanceScale
					>> patch.BaseFov >> patch.AimFov >> patch.Fov
					>> patch.CollisionLayer >> patch.CollisionMask
					>> patch.ShakeAmplitude >> patch.ShakeFrequency))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].FollowCamera)
					entities[it->second].FollowCamera = FollowCameraComponent{};
				FollowCameraComponent& follow = *entities[it->second].FollowCamera;
				follow.Mode = static_cast<FollowCameraMode>(glm::clamp(mode, 0, 3));
				follow.LockTarget = patch.LockTarget;
				follow.ActionAim = patch.ActionAim;
				follow.ShoulderOffset = patch.ShoulderOffset;
				follow.AimDistanceScale = glm::clamp(patch.AimDistanceScale, 0.1f, 3.0f);
				follow.BaseFov = patch.BaseFov;
				follow.AimFov = patch.AimFov;
				follow.Fov = patch.Fov;
				follow.CollisionLayer = (std::min)(patch.CollisionLayer, 31u);
				follow.CollisionMask = patch.CollisionMask;
				follow.ShakeAmplitude = patch.ShakeAmplitude;
				follow.ShakeFrequency = patch.ShakeFrequency;
			}
			else if (token == "character")
			{
				EntityId savedId = InvalidEntityId;
				CharacterControllerComponent character;
				int enabled = 1;
				int rotateToMovement = 1;
				int rotateToCamera = 0;
				int rootMotion = 1;
				int useInput = 1;
				int cameraRelative = 1;
				int driveAnim = 1;
				int footIk = 1;
				int autoCamera = 1;
				float legacyCameraDistance = 0.0f;
				float legacyCameraPivot = 0.0f;
				int cameraCollision = 1;
				if (!(stream >> savedId >> enabled
					>> character.Radius >> character.Height >> character.CenterOffset
					>> character.Mass >> character.GravityScale >> character.MaxSlopeDegrees
					>> character.StepHeight >> character.SnapToGround >> character.SkinWidth
					>> character.CollisionLayer >> character.CollisionMask
					>> character.WalkSpeed >> character.RunSpeed >> character.SprintSpeed
					>> character.CrouchSpeed >> character.CrouchHeight
					>> character.Acceleration >> character.Deceleration >> character.AirControl
					>> character.RotationSpeed >> rotateToMovement >> rotateToCamera
					>> character.JumpVelocity >> character.MaxJumpCount
					>> character.CoyoteTime >> character.JumpBuffer >> character.PushStrength
					>> rootMotion >> character.RootMotionScale
					>> useInput >> cameraRelative >> character.SkeletonSlot >> driveAnim
					>> footIk >> autoCamera >> legacyCameraDistance
					>> legacyCameraPivot >> cameraCollision))
					return false;
				(void)autoCamera;
				(void)legacyCameraDistance;
				(void)legacyCameraPivot;
				(void)cameraCollision;
				character.Enabled = enabled != 0;
				character.FacingMode = rotateToCamera != 0 ? CharacterFacingMode::Camera
					: rotateToMovement != 0 ? CharacterFacingMode::Movement : CharacterFacingMode::None;
				character.EnableRootMotion = rootMotion != 0;
				character.UseInput = useInput != 0;
				character.CameraRelative = cameraRelative != 0;
				character.DriveAnimationParameters = driveAnim != 0;
				character.FootIkEnabled = footIk != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Character = character;
			}
			else if (token == "characterstrings")
			{
				EntityId savedId = InvalidEntityId;
				CharacterControllerComponent strings;
				std::string legacyActionLook;
				if (!(stream >> savedId
					>> std::quoted(strings.ActionMove) >> std::quoted(legacyActionLook)
					>> std::quoted(strings.ActionJump) >> std::quoted(strings.ActionSprint)
					>> std::quoted(strings.ActionCrouch)
					>> std::quoted(strings.ParamSpeed) >> std::quoted(strings.ParamGrounded)
					>> std::quoted(strings.ParamVerticalVelocity) >> std::quoted(strings.ParamJump)
					>> std::quoted(strings.ParamCrouch)
					>> std::quoted(strings.ParamMoveX) >> std::quoted(strings.ParamMoveY)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				CharacterControllerComponent& character = *entities[it->second].Character;
				(void)legacyActionLook;
				character.ActionMove = strings.ActionMove;
				character.ActionJump = strings.ActionJump;
				character.ActionSprint = strings.ActionSprint;
				character.ActionCrouch = strings.ActionCrouch;
				character.ParamSpeed = strings.ParamSpeed;
				character.ParamGrounded = strings.ParamGrounded;
				character.ParamVerticalVelocity = strings.ParamVerticalVelocity;
				character.ParamJump = strings.ParamJump;
				character.ParamCrouch = strings.ParamCrouch;
				character.ParamMoveX = strings.ParamMoveX;
				character.ParamMoveY = strings.ParamMoveY;
			}
			else if (token == "characterstrings2")
			{
				EntityId savedId = InvalidEntityId;
				CharacterControllerComponent strings;
				if (!(stream >> savedId >> std::quoted(strings.ActionSlide)
					>> std::quoted(strings.ActionDropThrough) >> std::quoted(strings.ActionInteract)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				CharacterControllerComponent& character = *entities[it->second].Character;
				character.ActionSlide = strings.ActionSlide;
				character.ActionDropThrough = strings.ActionDropThrough;
				character.ActionInteract = strings.ActionInteract;
			}
			else if (token == "character2")
			{
				EntityId savedId = InvalidEntityId;
				CharacterControllerComponent patch;
				int shape = 0;
				int mode = 0;
				int variableJump = 1;
				if (!(stream >> savedId >> shape
					>> patch.BoxHalfExtents.x >> patch.BoxHalfExtents.y >> patch.BoxHalfExtents.z
					>> mode >> patch.LadderSpeed >> patch.SwimSpeed >> patch.FlySpeed
					>> patch.SlideSpeed >> patch.SlideDeceleration
					>> variableJump >> patch.JumpReleaseGravityMultiplier
					>> patch.InteractionDistance))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				CharacterControllerComponent& character = *entities[it->second].Character;
				character.Shape = static_cast<CharacterBodyShape>(glm::clamp(shape, 0, 2));
				character.BoxHalfExtents = patch.BoxHalfExtents;
				character.MovementMode = static_cast<CharacterMovementMode>(glm::clamp(mode, 0, 4));
				character.LadderSpeed = patch.LadderSpeed;
				character.SwimSpeed = patch.SwimSpeed;
				character.FlySpeed = patch.FlySpeed;
				character.SlideSpeed = patch.SlideSpeed;
				character.SlideDeceleration = patch.SlideDeceleration;
				character.VariableJumpHeight = variableJump != 0;
				character.JumpReleaseGravityMultiplier = patch.JumpReleaseGravityMultiplier;
				character.InteractionDistance = patch.InteractionDistance;
			}
			else if (token == "characterforward")
			{
				EntityId savedId = InvalidEntityId;
				float offsetDegrees = 0.0f;
				int assigned = 0;
				if (!(stream >> savedId >> offsetDegrees >> assigned))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				entities[it->second].Character->ModelForwardYawOffsetDegrees = offsetDegrees;
				entities[it->second].Character->ModelForwardOffsetAssigned = assigned != 0;
			}
			else if (token == "characterfoot")
			{
				EntityId savedId = InvalidEntityId;
				int side = 0;
				CharacterFootIkConfig foot;
				int enabled = 1;
				if (!(stream >> savedId >> side >> enabled
					>> std::quoted(foot.FootBone) >> std::quoted(foot.ControlBone)
					>> std::quoted(foot.ChainRootBone)
					>> foot.RaycastDistance >> foot.GroundOffset >> foot.Weight))
					return false;
				foot.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				auto& entries = entities[it->second].Character->FootIkEntries;
				if (side < 0 || side > 1)
					return false;
				if (entries.size() <= static_cast<std::size_t>(side))
					entries.resize(static_cast<std::size_t>(side) + 1);
				foot.Name = side == 0 ? "Left Foot" : "Right Foot";
				entries[static_cast<std::size_t>(side)] = foot;
			}
			else if (token == "characterfoot2")
			{
				EntityId savedId = InvalidEntityId;
				int left = 1;
				int right = 1;
				if (!(stream >> savedId >> left >> right))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				auto& entries = entities[it->second].Character->FootIkEntries;
				if (entries.size() < 2)
					entries.resize(2);
				if (entries[0].Name.empty())
					entries[0].Name = "Left Foot";
				if (entries[1].Name.empty())
					entries[1].Name = "Right Foot";
				entries[0].AlignToGround = left != 0;
				entries[1].AlignToGround = right != 0;
			}
			else if (token == "characterfoot3")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t footIndex = 0;
				int enabled = 1;
				int align = 1;
				CharacterFootIkConfig foot;
				if (!(stream >> savedId >> footIndex >> enabled >> align
					>> foot.RaycastDistance >> foot.GroundOffset >> foot.Weight
					>> std::quoted(foot.Name) >> std::quoted(foot.FootBone)
					>> std::quoted(foot.ControlBone) >> std::quoted(foot.ChainRootBone)))
					return false;
				foot.Enabled = enabled != 0;
				foot.AlignToGround = align != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Character)
					entities[it->second].Character = CharacterControllerComponent{};
				auto& entries = entities[it->second].Character->FootIkEntries;
				if (footIndex == 0)
					entries.clear();
				if (footIndex >= 1024)
					return false;
				if (entries.size() <= footIndex)
					entries.resize(footIndex + 1);
				entries[footIndex] = std::move(foot);
			}
			else if (token == "light")
			{
				EntityId savedId = InvalidEntityId;
				LightComponent light;
				if (!(stream >> savedId
					>> light.Direction.x >> light.Direction.y >> light.Direction.z
					>> light.Color.x >> light.Color.y >> light.Color.z
					>> light.Intensity))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Light = light;
			}
			else if (token == "mesh")
			{
				EntityId savedId = InvalidEntityId;
				AssetId meshId = INVALID_ASSET_ID;
				int visible = 1;
				if (!(stream >> savedId >> meshId >> visible))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Mesh = MeshComponent{ meshId, visible != 0 };
			}
			else if (token == "material")
			{
				EntityId savedId = InvalidEntityId;
				MaterialOverride materialOverride;
				MaterialAsset& value = materialOverride.Value;
				if (!(stream >> savedId >> materialOverride.Material
					>> value.baseColorFactor.x >> value.baseColorFactor.y
					>> value.baseColorFactor.z >> value.baseColorFactor.w
					>> value.metallicFactor >> value.roughnessFactor
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::BaseColor)]
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::MetallicRoughness)]
					>> value.TextureIds[MaterialTextureIndex(MaterialTextureSlot::Normal)]
					>> std::quoted(value.name)))
					return false;
				int alphaMode = 0;
				float alphaCutoff = 0.5f;
				int doubleSided = 0;
				if (stream >> alphaMode >> alphaCutoff >> doubleSided)
				{
					if (alphaMode < 0 || alphaMode > static_cast<int>(MaterialAlphaMode::Blend))
						return false;
					value.alphaMode = static_cast<MaterialAlphaMode>(alphaMode);
					value.alphaCutoff = std::clamp(alphaCutoff, 0.0f, 1.0f);
					value.doubleSided = doubleSided != 0;
				}

				float specularFactor = 1.0f;
				glm::vec3 specularColor{ 1.0f };
				float anisotropyFactor = 0.0f;
				float anisotropyRotation = 0.0f;
				glm::vec3 sheenColor{ 0.0f };
				float sheenRoughness = 0.0f;
				float clearcoat = 0.0f;
				float clearcoatRoughness = 0.0f;
				float subsurface = 0.0f;
				float transmission = 0.0f;
				float ior = 1.5f;
				float thickness = 0.0f;
				glm::vec3 attenuationColor{ 1.0f };
				float attenuationDistance = 0.0f;
				if (stream >> specularFactor
					>> specularColor.x >> specularColor.y >> specularColor.z
					>> anisotropyFactor >> anisotropyRotation
					>> sheenColor.x >> sheenColor.y >> sheenColor.z >> sheenRoughness
					>> clearcoat >> clearcoatRoughness
					>> subsurface >> transmission
					>> ior >> thickness
					>> attenuationColor.x >> attenuationColor.y >> attenuationColor.z
					>> attenuationDistance)
				{
					value.specularFactor = std::clamp(specularFactor, 0.0f, 1.0f);
					value.specularColorFactor = glm::clamp(specularColor, 0.0f, 1.0f);
					value.anisotropyFactor = std::clamp(anisotropyFactor, 0.0f, 1.0f);
					value.anisotropyRotation = anisotropyRotation;
					value.sheenColorFactor = glm::clamp(sheenColor, 0.0f, 1.0f);
					value.sheenRoughnessFactor = std::clamp(sheenRoughness, 0.0f, 1.0f);
					value.clearcoatFactor = std::clamp(clearcoat, 0.0f, 1.0f);
					value.clearcoatRoughnessFactor = std::clamp(clearcoatRoughness, 0.0f, 1.0f);
					value.subsurfaceFactor = std::clamp(subsurface, 0.0f, 1.0f);
					value.transmissionFactor = std::clamp(transmission, 0.0f, 1.0f);
					value.ior = std::clamp(ior, 1.0f, 3.0f);
					value.thicknessFactor = (std::max)(thickness, 0.0f);
					value.attenuationColor = glm::clamp(attenuationColor, 0.0001f, 1.0f);
					value.attenuationDistance = (std::max)(attenuationDistance, 0.0f);
				}

				// Optional extended material tail: emissive, occlusion, iridescence, dispersion,
				// unlit, diffuse transmission, remaining texture slots and KHR_texture_transform.
				stream.clear();
				glm::vec3 emissiveFactor{ 0.0f };
				float emissiveStrength = 1.0f;
				float occlusionStrength = 1.0f;
				float normalScale = 1.0f;
				float iridescenceFactor = 0.0f;
				float iridescenceIor = 1.3f;
				float iridescenceThicknessMin = 100.0f;
				float iridescenceThicknessMax = 400.0f;
				float dispersion = 0.0f;
				int unlit = 0;
				glm::vec3 diffuseTransmissionColor{ 1.0f };
				auto extraTextureIds = value.TextureIds;
				std::array<MaterialUvTransform, MaterialTextureCount> textureTransforms{};
				bool parsedExtended = static_cast<bool>(stream
					>> emissiveFactor.x >> emissiveFactor.y >> emissiveFactor.z
					>> emissiveStrength >> occlusionStrength >> normalScale
					>> iridescenceFactor >> iridescenceIor
					>> iridescenceThicknessMin >> iridescenceThicknessMax
					>> dispersion >> unlit
					>> diffuseTransmissionColor.x >> diffuseTransmissionColor.y >> diffuseTransmissionColor.z);
				if (parsedExtended)
				{
					for (std::size_t slot = 3; slot < MaterialTextureCount && parsedExtended; ++slot)
						parsedExtended = static_cast<bool>(stream >> extraTextureIds[slot]);
					for (std::size_t slot = 0; slot < MaterialTextureCount && parsedExtended; ++slot)
					{
						MaterialUvTransform uv;
						int texCoord = 0;
						parsedExtended = static_cast<bool>(stream
							>> uv.Offset.x >> uv.Offset.y >> uv.Scale.x >> uv.Scale.y >> uv.Rotation >> texCoord);
						uv.TexCoord = texCoord >= 1 ? 1 : 0;
						textureTransforms[slot] = uv;
					}
				}
				if (parsedExtended)
				{
					value.emissiveFactor = emissiveFactor;
					value.emissiveStrength = (std::max)(emissiveStrength, 0.0f);
					value.occlusionStrength = std::clamp(occlusionStrength, 0.0f, 1.0f);
					value.normalScale = normalScale;
					value.iridescenceFactor = std::clamp(iridescenceFactor, 0.0f, 1.0f);
					value.iridescenceIor = std::clamp(iridescenceIor, 1.0f, 2.333f);
					value.iridescenceThicknessMin = (std::max)(iridescenceThicknessMin, 0.0f);
					value.iridescenceThicknessMax = (std::max)(iridescenceThicknessMax, 0.0f);
					value.dispersion = (std::max)(dispersion, 0.0f);
					value.unlit = unlit != 0;
					value.diffuseTransmissionColorFactor = glm::clamp(diffuseTransmissionColor, 0.0f, 1.0f);
					value.TextureIds = extraTextureIds;
					value.TextureTransforms = textureTransforms;
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Mesh)
					return false;
				entities[it->second].Mesh->MaterialOverrides.push_back(std::move(materialOverride));
			}
			else if (token == "animation")
			{
				EntityId savedId = InvalidEntityId;
				AnimationComponent animation;
				int loop = 1;
				int playing = 1;
				if (!(stream >> savedId >> animation.Animation >> animation.Time >> animation.Speed
					>> loop >> playing))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				animation.Loop = loop != 0;
				animation.Playing = playing != 0;
				entities[it->second].Animation = animation;
			}
			else if (token == "animcurrent")
			{
				EntityId savedId = InvalidEntityId;
				std::string state;
				if (!(stream >> savedId >> std::quoted(state)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				entities[it->second].Animation->CurrentState = std::move(state);
			}
			else if (token == "animparam")
			{
				EntityId savedId = InvalidEntityId;
				AnimationParameter parameter;
				int type = 0;
				if (!(stream >> savedId >> std::quoted(parameter.Name) >> type
					>> parameter.Value >> parameter.DefaultValue))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				parameter.Type = static_cast<AnimationParameterType>(glm::clamp(type, 0, 2));
				entities[it->second].Animation->Parameters.push_back(std::move(parameter));
			}
			else if (token == "animstate")
			{
				EntityId savedId = InvalidEntityId;
				AnimationState state;
				int loop = 1;
				int rootMotion = 0;
				int bindPose = 0;
				std::size_t eventCount = 0;
				if (!(stream >> savedId >> std::quoted(state.Name)
					>> state.Clip >> state.SecondClip >> std::quoted(state.BlendParameter)
					>> loop >> state.Speed >> rootMotion >> bindPose >> eventCount))
					return false;
				state.Loop = loop != 0;
				state.RootMotion = rootMotion != 0;
				state.RootMotionMode = state.RootMotion ? AnimationRootMotionMode::Horizontal
					: AnimationRootMotionMode::None;
				state.BindPose = bindPose != 0;
				eventCount = (std::min)(eventCount, static_cast<std::size_t>(256));
				for (std::size_t i = 0; i < eventCount; ++i)
				{
					AnimationStateEvent event;
					if (!(stream >> event.Time >> std::quoted(event.Name)))
						return false;
					state.Events.push_back(std::move(event));
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				entities[it->second].Animation->States.push_back(std::move(state));
			}
			else if (token == "animstate2")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t stateIndex = 0;
				AnimationState patch;
				int rootMode = 0;
				int lockRotation = 0;
				if (!(stream >> savedId >> stateIndex >> patch.ThirdClip >> patch.FourthClip
					>> std::quoted(patch.BlendParameterY) >> std::quoted(patch.SpeedParameter)
					>> rootMode >> lockRotation >> patch.GraphX >> patch.GraphY))
					return false;
				patch.RootMotionMode = static_cast<AnimationRootMotionMode>(glm::clamp(rootMode, 0, 4));
				patch.RootMotionLockRotation = lockRotation != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					stateIndex >= entities[it->second].Animation->States.size())
					return false;
				AnimationState& state = entities[it->second].Animation->States[stateIndex];
				state.ThirdClip = patch.ThirdClip;
				state.FourthClip = patch.FourthClip;
				state.BlendParameterY = patch.BlendParameterY;
				state.SpeedParameter = patch.SpeedParameter;
				state.RootMotionMode = patch.RootMotionMode;
				state.RootMotionLockRotation = patch.RootMotionLockRotation;
				state.GraphX = patch.GraphX;
				state.GraphY = patch.GraphY;
			}
			else if (token == "animevent2")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t stateIndex = 0;
				std::size_t eventIndex = 0;
				std::string payload;
				if (!(stream >> savedId >> stateIndex >> eventIndex >> std::quoted(payload)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					stateIndex >= entities[it->second].Animation->States.size())
					return false;
				AnimationState& state = entities[it->second].Animation->States[stateIndex];
				if (eventIndex < state.Events.size())
					state.Events[eventIndex].Payload = payload;
			}
			else if (token == "animevent3")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t stateIndex = 0;
				std::size_t eventIndex = 0;
				int payloadType = 0;
				int priority = 0;
				int enabled = 1;
				if (!(stream >> savedId >> stateIndex >> eventIndex >> payloadType >> priority >> enabled))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					stateIndex >= entities[it->second].Animation->States.size())
					return false;
				AnimationState& state = entities[it->second].Animation->States[stateIndex];
				if (eventIndex < state.Events.size())
				{
					AnimationStateEvent& event = state.Events[eventIndex];
					event.PayloadType = static_cast<AnimationEventPayloadType>(glm::clamp(payloadType, 0, 5));
					event.Priority = priority;
					event.Enabled = enabled != 0;
				}
			}
			else if (token == "animeventdef")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t index = 0;
				AnimationEventDefinition definition;
				int payloadType = 0;
				int enabled = 1;
				if (!(stream >> savedId >> index >> payloadType >> definition.Priority >> enabled
					>> definition.GraphX >> definition.GraphY
					>> std::quoted(definition.Name) >> std::quoted(definition.DefaultPayload)
					>> std::quoted(definition.Description)))
					return false;
				if (index >= 4096)
					return false;
				definition.PayloadType = static_cast<AnimationEventPayloadType>(glm::clamp(payloadType, 0, 5));
				definition.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				auto& definitions = entities[it->second].Animation->EventDefinitions;
				if (definitions.size() <= index)
					definitions.resize(index + 1);
				definitions[index] = std::move(definition);
			}
			else if (token == "animeventlink")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t index = 0;
				AnimationEventBinding binding;
				int source = 0;
				int enabled = 1;
				int useCondition = 0;
				int compare = 0;
				int usePayloadOverride = 0;
				if (!(stream >> savedId >> index >> source >> enabled
					>> std::quoted(binding.SourceState) >> binding.TransitionIndex >> binding.Time
					>> useCondition >> compare >> binding.ConditionThreshold >> usePayloadOverride
					>> std::quoted(binding.Event) >> std::quoted(binding.ConditionParameter)
					>> std::quoted(binding.PayloadOverride)))
					return false;
				if (index >= 4096)
					return false;
				binding.Source = static_cast<AnimationEventSourceType>(glm::clamp(source, 0, 7));
				binding.Enabled = enabled != 0;
				binding.UseCondition = useCondition != 0;
				binding.ConditionCompare = static_cast<AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
				binding.UsePayloadOverride = usePayloadOverride != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				auto& bindings = entities[it->second].Animation->EventBindings;
				if (bindings.size() <= index)
					bindings.resize(index + 1);
				bindings[index] = std::move(binding);
			}
			else if (token == "animeventgraph")
			{
				EntityId savedId = InvalidEntityId;
				float panX = 0.0f;
				float panY = 0.0f;
				float zoom = 1.0f;
				if (!(stream >> savedId >> panX >> panY >> zoom))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				AnimationComponent& animation = *entities[it->second].Animation;
				animation.EventGraphPanX = panX;
				animation.EventGraphPanY = panY;
				animation.EventGraphZoom = glm::clamp(zoom, 0.25f, 4.0f);
			}
			else if (token == "animblend")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t stateIndex = 0;
				std::size_t nodeIndex = 0;
				AnimationBlendNode node;
				if (!(stream >> savedId >> stateIndex >> nodeIndex >> std::quoted(node.Name)
					>> node.Clip >> node.X >> node.Y >> node.GraphX >> node.GraphY))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					stateIndex >= entities[it->second].Animation->States.size())
					return false;
				auto& nodes = entities[it->second].Animation->States[stateIndex].BlendNodes;
				if (nodeIndex >= nodes.size())
					nodes.resize(nodeIndex + 1);
				nodes[nodeIndex] = node;
			}
			else if (token == "animtransition")
			{
				EntityId savedId = InvalidEntityId;
				AnimationTransition transition;
				int compare = 0;
				if (!(stream >> savedId >> std::quoted(transition.FromState)
					>> std::quoted(transition.ToState) >> std::quoted(transition.Parameter)
					>> compare >> transition.Threshold >> transition.Duration))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				transition.Compare = static_cast<AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
				entities[it->second].Animation->Transitions.push_back(std::move(transition));
			}
			else if (token == "animtransition2")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t transitionIndex = 0;
				AnimationTransition patch;
				int allConditions = 1;
				int interrupt = 0;
				int easing = 0;
				std::size_t conditionCount = 0;
				if (!(stream >> savedId >> transitionIndex >> allConditions
					>> patch.ExitTime >> patch.Offset >> interrupt >> easing >> conditionCount))
					return false;
				patch.AllConditions = allConditions != 0;
				patch.Interrupt = static_cast<AnimationTransitionInterrupt>(glm::clamp(interrupt, 0, 3));
				patch.Easing = static_cast<AnimationTransitionEasing>(glm::clamp(easing, 0, 1));
				conditionCount = (std::min)(conditionCount, static_cast<std::size_t>(32));
				for (std::size_t i = 0; i < conditionCount; ++i)
				{
					AnimationTransitionCondition condition;
					int compare = 0;
					if (!(stream >> std::quoted(condition.Parameter) >> compare >> condition.Threshold))
						return false;
					condition.Compare = static_cast<AnimationTransitionCompare>(glm::clamp(compare, 0, 4));
					patch.Conditions.push_back(std::move(condition));
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					transitionIndex >= entities[it->second].Animation->Transitions.size())
					return false;
				AnimationTransition& transition = entities[it->second].Animation->Transitions[transitionIndex];
				transition.AllConditions = patch.AllConditions;
				transition.ExitTime = patch.ExitTime;
				transition.Offset = patch.Offset;
				transition.Interrupt = patch.Interrupt;
				transition.Easing = patch.Easing;
				transition.Conditions = std::move(patch.Conditions);
			}
			else if (token == "animlayer")
			{
				EntityId savedId = InvalidEntityId;
				AnimationLayer layer;
				int additive = 1;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(layer.Name) >> layer.Clip
					>> std::quoted(layer.BlendParameter) >> layer.Weight >> additive >> enabled))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Animation)
					entities[it->second].Animation = AnimationComponent{};
				layer.Additive = additive != 0;
				layer.Enabled = enabled != 0;
				entities[it->second].Animation->Layers.push_back(std::move(layer));
			}
			else if (token == "animlayer2")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t layerIndex = 0;
				int maskRoot = -1;
				int maskDepth = -1;
				if (!(stream >> savedId >> layerIndex >> maskRoot >> maskDepth))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					layerIndex >= entities[it->second].Animation->Layers.size())
					return false;
				entities[it->second].Animation->Layers[layerIndex].MaskRootBone = maskRoot;
				entities[it->second].Animation->Layers[layerIndex].MaskDepth = maskDepth;
			}
			else if (token == "animlayer3")
			{
				EntityId savedId = InvalidEntityId;
				std::size_t layerIndex = 0;
				std::size_t count = 0;
				if (!(stream >> savedId >> layerIndex >> count))
					return false;
				count = (std::min)(count, static_cast<std::size_t>(256));
				std::vector<std::uint8_t> mask(count, 0);
				for (std::size_t i = 0; i < count; ++i)
				{
					int value = 0;
					if (!(stream >> value))
						return false;
					mask[i] = value != 0 ? 1 : 0;
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end() || !entities[it->second].Animation ||
					layerIndex >= entities[it->second].Animation->Layers.size())
					return false;
				entities[it->second].Animation->Layers[layerIndex].BoneMask = std::move(mask);
			}
			else if (token == "socketattach")
			{
				EntityId savedId = InvalidEntityId;
				SocketAttachmentComponent attachment;
				if (!(stream >> savedId >> attachment.Target >> attachment.SkeletonSlot
					>> std::quoted(attachment.Socket)
					>> attachment.OffsetPosition.x >> attachment.OffsetPosition.y >> attachment.OffsetPosition.z
					>> attachment.OffsetRotation.x >> attachment.OffsetRotation.y >> attachment.OffsetRotation.z
					>> attachment.OffsetScale.x >> attachment.OffsetScale.y >> attachment.OffsetScale.z))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].SocketAttachment = attachment;
			}
			else if (token == "script")
			{
				EntityId savedId = InvalidEntityId;
				AssetId scriptId = INVALID_ASSET_ID;
				if (!(stream >> savedId >> scriptId))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Scripts.push_back(scriptId);
			}
			else if (token == "behavior")
			{
				EntityId savedId = InvalidEntityId;
				std::string name;
				if (!(stream >> savedId >> std::quoted(name)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!name.empty())
					entities[it->second].Behaviors.push_back(std::move(name));
			}
			else if (token == "rigidbody")
			{
				EntityId savedId = InvalidEntityId;
				int motion = 0;
				int enabled = 1;
				RigidBodyComponent body;
				if (!(stream >> savedId >> motion >> body.Mass >> body.Friction >> body.Restitution
					>> body.GravityScale >> enabled))
					return false;
				// New files store collision layer/mask after enabled. Older files
				// stored an optional global ragdoll flag as the single trailing field.
				int firstTrailing = 0;
				std::uint32_t parsedLayer = 0;
				std::uint32_t parsedMask = 0xFFFFFFFFu;
				if (stream >> firstTrailing)
				{
					if (stream >> parsedLayer >> parsedMask)
					{
						body.CollisionLayer = (std::min)(parsedLayer, 31u);
						body.CollisionMask = parsedMask;
					}
					else if (firstTrailing != 0)
					{
						PhysicsSolver solver;
						solver.Name = "Migrated Ragdoll";
						solver.Type = PhysicsSolverType::Ragdoll;
						solver.SkeletonSlot = 0;
						solver.RootBone = -1;
						solver.Depth = -1;
						solver.IncludeControlBones = false;
						body.Solvers.push_back(std::move(solver));
					}
				}
				if (motion < static_cast<int>(RigidBodyType::Static) || motion > static_cast<int>(RigidBodyType::Dynamic))
					return false;
				body.Motion = static_cast<RigidBodyType>(motion);
				body.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Physics = body;
			}
			else if (token == "rigidbody2")
			{
				EntityId savedId = InvalidEntityId;
				int oneWay = 0;
				std::string surfaceName = "Default";
				if (!(stream >> savedId >> oneWay >> std::quoted(surfaceName)))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				entities[it->second].Physics->OneWayPlatform = oneWay != 0;
				entities[it->second].Physics->SurfaceName = surfaceName;
			}
			else if (token == "solver")
			{
				EntityId savedId = InvalidEntityId;
				PhysicsSolver solver;
				int type = 0;
				int includeControls = 1;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(solver.Name) >> type
					>> solver.SkeletonSlot >> solver.RootBone >> solver.Depth
					>> includeControls >> enabled
					>> solver.GravityScale >> solver.LinearDamping >> solver.AngularDamping))
					return false;
				if (type < static_cast<int>(PhysicsSolverType::Ragdoll) ||
					type > static_cast<int>(PhysicsSolverType::PhysicalAnimation))
					type = static_cast<int>(PhysicsSolverType::Ragdoll);
				solver.Type = static_cast<PhysicsSolverType>(type);
				solver.IncludeControlBones = includeControls != 0;
				solver.Enabled = enabled != 0;
				float driveStrength = solver.DriveStrength;
				float driveDamping = solver.DriveDamping;
				float maxDriveForce = solver.MaxDriveForce;
				if (stream >> driveStrength >> driveDamping >> maxDriveForce)
				{
					solver.DriveStrength = driveStrength;
					solver.DriveDamping = driveDamping;
					solver.MaxDriveForce = maxDriveForce;
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				entities[it->second].Physics->Solvers.push_back(std::move(solver));
			}
			else if (token == "solverbone")
			{
				EntityId savedId = InvalidEntityId;
				std::string solverName;
				PhysicsBoneOverride boneOverride;
				int collisionEnabled = 1;
				if (!(stream >> savedId >> std::quoted(solverName)
					>> boneOverride.SkeletonSlot >> boneOverride.BoneIndex
					>> boneOverride.MassScale >> boneOverride.GravityScale
					>> boneOverride.LinearDamping >> boneOverride.AngularDamping
					>> boneOverride.DriveStrengthScale >> collisionEnabled
					>> boneOverride.CollisionLayer >> boneOverride.CollisionMask))
					return false;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				auto& solvers = entities[it->second].Physics->Solvers;
				PhysicsSolver* solver = nullptr;
				for (PhysicsSolver& candidate : solvers)
				{
					if (candidate.Name == solverName)
					{
						solver = &candidate;
						break;
					}
				}
				if (!solver && !solvers.empty())
					solver = &solvers.front();
				if (!solver)
					return false;
				boneOverride.CollisionEnabled = collisionEnabled != 0;
				solver->BoneOverrides.push_back(boneOverride);
			}
			else if (token == "collider")
			{
				EntityId savedId = InvalidEntityId;
				ColliderData collider;
				int target = 0;
				int shape = 0;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(collider.Name) >> target
					>> collider.SkeletonSlot >> collider.BoneIndex >> shape
					>> collider.ShapeSize.x >> collider.ShapeSize.y >> collider.ShapeSize.z
					>> collider.Radius >> collider.Height
					>> collider.LocalPosition.x >> collider.LocalPosition.y >> collider.LocalPosition.z
					>> collider.LocalRotation.x >> collider.LocalRotation.y >> collider.LocalRotation.z
					>> enabled))
					return false;
				if (target < static_cast<int>(ColliderTarget::Entity) || target > static_cast<int>(ColliderTarget::Bone))
					return false;
				if (shape < static_cast<int>(ColliderType::Box) || shape > static_cast<int>(ColliderType::ConvexHull))
					return false;
				collider.Target = static_cast<ColliderTarget>(target);
				collider.Shape = static_cast<ColliderType>(shape);
				collider.Enabled = enabled != 0;
				std::size_t pointCount = 0;
				if (stream >> pointCount)
				{
					if (collider.Shape == ColliderType::ConvexHull)
					{
						pointCount = (std::min)(pointCount, static_cast<std::size_t>(256));
						collider.HullPoints.resize(pointCount);
						for (glm::vec3& point : collider.HullPoints)
						{
							if (!(stream >> point.x >> point.y >> point.z))
							{
								collider.HullPoints.clear();
								break;
							}
						}
					}
					int parsedSensor = 0;
					std::uint32_t parsedLayer = 0;
					std::uint32_t parsedMask = 0xFFFFFFFFu;
					if (stream >> parsedSensor >> parsedLayer >> parsedMask)
					{
						collider.IsSensor = parsedSensor != 0;
						collider.CollisionLayer = (std::min)(parsedLayer, 31u);
						collider.CollisionMask = parsedMask;
					}
				}
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				if (!entities[it->second].Physics)
					entities[it->second].Physics = RigidBodyComponent{};
				entities[it->second].Physics->Colliders.push_back(std::move(collider));
			}
			else if (token == "constraint")
			{
				EntityId savedId = InvalidEntityId;
				EntityId bodyAEntity = InvalidEntityId;
				EntityId bodyBEntity = InvalidEntityId;
				int bodyACollider = -1;
				int bodyBCollider = -1;
				PhysicsConstraint constraint;
				int type = 0;
				int enabled = 1;
				if (!(stream >> savedId >> std::quoted(constraint.Name) >> type
					>> bodyAEntity >> bodyACollider
					>> bodyBEntity >> bodyBCollider
					>> constraint.LocalAnchorA.x >> constraint.LocalAnchorA.y >> constraint.LocalAnchorA.z
					>> constraint.LocalAnchorB.x >> constraint.LocalAnchorB.y >> constraint.LocalAnchorB.z
					>> constraint.Axis.x >> constraint.Axis.y >> constraint.Axis.z
					>> constraint.LimitsMin >> constraint.LimitsMax))
					return false;
				std::vector<std::string> tail;
				for (std::string tokenValue; stream >> tokenValue;)
					tail.push_back(std::move(tokenValue));
				enabled = 1;
				const bool legacyColliderEndpoints = tail.size() < 8;
				if (tail.size() == 1)
				{
					enabled = std::stoi(tail[0]);
				}
				else if (tail.size() >= 4)
				{
					constraint.ConeAngle = std::stof(tail[0]);
					constraint.Friction = std::stof(tail[1]);
					constraint.Priority = std::stoi(tail[2]);
					enabled = std::stoi(tail[3]);
					if (!legacyColliderEndpoints)
					{
						const int bodyASlot = std::stoi(tail[4]);
						const int bodyABone = std::stoi(tail[5]);
						const int bodyBSlot = std::stoi(tail[6]);
						const int bodyBBone = std::stoi(tail[7]);
						auto parseEndpoint = [](EntityId entity, int slot, int bone) {
							if (slot >= 0 && bone >= 0)
								return PhysicsBodyRef::BoneTarget(entity, slot, bone);
							return PhysicsBodyRef::EntityTarget(entity);
						};
						constraint.BodyA = parseEndpoint(bodyAEntity, bodyASlot, bodyABone);
						constraint.BodyB = parseEndpoint(bodyBEntity, bodyBSlot, bodyBBone);
					}
					if (tail.size() >= 14)
					{
						constraint.CollideConnected = std::stoi(tail[8]) != 0;
						constraint.MotorEnabled = std::stoi(tail[9]) != 0;
						constraint.MotorFrequency = std::stof(tail[10]);
						constraint.MotorDamping = std::stof(tail[11]);
						constraint.MotorTarget = std::stof(tail[12]);
						constraint.MotorMaxForce = std::stof(tail[13]);
					}
				}
				else
				{
					return false;
				}
				if (type < static_cast<int>(ConstraintType::Fixed) || type > static_cast<int>(ConstraintType::SwingTwist))
					return false;
				constraint.Type = static_cast<ConstraintType>(type);
				constraint.Enabled = enabled != 0;
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				const std::size_t ownerIndex = it->second;
				if (!entities[ownerIndex].Physics)
					entities[ownerIndex].Physics = RigidBodyComponent{};
				const std::size_t constraintIndex = entities[ownerIndex].Physics->Constraints.size();
				entities[ownerIndex].Physics->Constraints.push_back(std::move(constraint));
				if (legacyColliderEndpoints)
				{
					legacyConstraints.push_back({
						ownerIndex,
						constraintIndex,
						bodyAEntity,
						bodyACollider,
						bodyBEntity,
						bodyBCollider
					});
				}
			}
			else if (token == "physics")
			{
				// Legacy single-collider format.
				EntityId savedId = InvalidEntityId;
				int motion = 0;
				int collider = 0;
				ColliderData legacy;
				RigidBodyComponent body;
				int enabled = 1;
				if (!(stream >> savedId >> motion >> collider
					>> legacy.ShapeSize.x >> legacy.ShapeSize.y >> legacy.ShapeSize.z
					>> legacy.Radius >> legacy.Height
					>> body.Mass >> body.Friction >> body.Restitution >> body.GravityScale
					>> enabled))
					return false;
				if (motion < static_cast<int>(RigidBodyType::Static) || motion > static_cast<int>(RigidBodyType::Dynamic))
					return false;
				if (collider < static_cast<int>(ColliderType::Box) || collider > static_cast<int>(ColliderType::Capsule))
					return false;
				body.Motion = static_cast<RigidBodyType>(motion);
				body.Enabled = enabled != 0;
				legacy.Shape = static_cast<ColliderType>(collider);
				body.Colliders.push_back(legacy);
				auto it = indexById.find(savedId);
				if (it == indexById.end())
					return false;
				entities[it->second].Physics = body;
			}
			else
			{
				return false;
			}
		}

		if (in.bad())
			return false;

		// Legacy scene files stored constraint endpoints as bone collider indices.
		// Convert them to direct bone endpoints and move their anchors/axis from
		// collider-local space into bone-local space.
		if (!legacyConstraints.empty())
		{
			std::unordered_map<std::size_t, std::vector<std::size_t>> removals;
			for (const PendingLegacyConstraint& pending : legacyConstraints)
			{
				auto& ownerPhysics = entities[pending.EntityIndex].Physics;
				if (!ownerPhysics || pending.ConstraintIndex >= ownerPhysics->Constraints.size())
					continue;
				PhysicsConstraint& constraint =
					ownerPhysics->Constraints[pending.ConstraintIndex];

				auto resolveEndpoint = [&](EntityId entityId, int colliderIndex,
					PhysicsBodyRef& out, glm::mat4& colliderLocal, bool& convertedFromCollider) {
					colliderLocal = glm::mat4(1.0f);
					convertedFromCollider = false;
					if (entityId == InvalidEntityId)
						return false;
					const auto endpointIt = indexById.find(entityId);
					if (endpointIt == indexById.end())
						return false;
					if (colliderIndex < 0)
					{
						out = PhysicsBodyRef::EntityTarget(entityId);
						return true;
					}
					const LoadedEntity& endpointEntity = entities[endpointIt->second];
					if (!endpointEntity.Physics || colliderIndex >= static_cast<int>(endpointEntity.Physics->Colliders.size()))
						return false;
					const ColliderData& collider =
						endpointEntity.Physics->Colliders[static_cast<std::size_t>(colliderIndex)];
					if (collider.Target != ColliderTarget::Bone ||
						collider.SkeletonSlot < 0 || collider.BoneIndex < 0)
					{
						return false;
					}
					out = PhysicsBodyRef::BoneTarget(entityId, collider.SkeletonSlot, collider.BoneIndex);
					colliderLocal = PhysicsColliderLocalTransformGet(collider);
					convertedFromCollider = true;
					return true;
				};

				glm::mat4 colliderLocalA(1.0f);
				glm::mat4 colliderLocalB(1.0f);
				bool convertedA = false;
				bool convertedB = false;
				const bool validA = resolveEndpoint(pending.BodyAEntity, pending.BodyACollider,
					constraint.BodyA, colliderLocalA, convertedA);
				const bool validB = resolveEndpoint(pending.BodyBEntity, pending.BodyBCollider,
					constraint.BodyB, colliderLocalB, convertedB);
				if (!validA || !validB)
				{
					removals[pending.EntityIndex].push_back(pending.ConstraintIndex);
					continue;
				}
				if (convertedA)
				{
					constraint.LocalAnchorA = glm::vec3(
						colliderLocalA * glm::vec4(constraint.LocalAnchorA, 1.0f));
					constraint.Axis = glm::vec3(glm::mat3(colliderLocalA) * constraint.Axis);
					const float axisLength = glm::length(constraint.Axis);
					if (axisLength > 0.000001f)
						constraint.Axis /= axisLength;
				}
				if (convertedB)
				{
					constraint.LocalAnchorB = glm::vec3(
						colliderLocalB * glm::vec4(constraint.LocalAnchorB, 1.0f));
				}
			}
			for (auto& [entityIndex, indices] : removals)
			{
				auto& physics = entities[entityIndex].Physics;
				if (!physics)
					continue;
				std::sort(indices.begin(), indices.end(), std::greater<std::size_t>());
				for (const std::size_t constraintIndex : indices)
				{
					if (constraintIndex < physics->Constraints.size())
					{
						physics->Constraints.erase(
							physics->Constraints.begin() + static_cast<std::ptrdiff_t>(constraintIndex));
					}
				}
			}
		}

		for (const LoadedEntity& entity : entities)
		{
			if (entity.SavedParent == InvalidEntityId)
				continue;
			if (entity.SavedParent == entity.SavedId || !indexById.contains(entity.SavedParent))
				return false;

			EntityId current = entity.SavedParent;
			std::size_t steps = 0;
			while (current != InvalidEntityId)
			{
				if (current == entity.SavedId || ++steps > entities.size())
					return false;
				auto it = indexById.find(current);
				if (it == indexById.end())
					return false;
				current = entities[it->second].SavedParent;
			}
		}

		Scene loaded;
		std::unordered_map<EntityId, EntityId> idRemap;
		for (const LoadedEntity& entity : entities)
		{
			const EntityId newId = loaded.CreateEntity(entity.Name.Name);
			idRemap.emplace(entity.SavedId, newId);

			auto& registry = loaded.m_Registry;
			if (entity.HasTransform)
			{
				if (auto* transform = registry.TryGet<TransformComponent>(newId))
					*transform = entity.Transform;
			}
			if (entity.Camera)
				registry.Emplace<CameraComponent>(newId, *entity.Camera);
			if (entity.FollowCamera)
				registry.Emplace<FollowCameraComponent>(newId, *entity.FollowCamera);
			if (entity.Character)
				registry.Emplace<CharacterControllerComponent>(newId, *entity.Character);
			if (entity.Light)
				registry.Emplace<LightComponent>(newId, *entity.Light);
			if (entity.Mesh)
				registry.Emplace<MeshComponent>(newId, *entity.Mesh);
			if (entity.Animation)
				registry.Emplace<AnimationComponent>(newId, *entity.Animation);
			if (!entity.Scripts.empty() || !entity.Behaviors.empty())
			{
				ScriptComponent component;
				component.Scripts = entity.Scripts;
				component.Behaviors = entity.Behaviors;
				registry.Emplace<ScriptComponent>(newId, std::move(component));
			}
			if (entity.Physics)
				registry.Emplace<RigidBodyComponent>(newId, *entity.Physics);
			if (entity.SocketAttachment)
				registry.Emplace<SocketAttachmentComponent>(newId, *entity.SocketAttachment);
		}

		for (const LoadedEntity& entity : entities)
		{
			if (entity.FollowCamera)
			{
				if (auto* follow = loaded.m_Registry.TryGet<FollowCameraComponent>(idRemap.at(entity.SavedId)))
				{
					const auto target = idRemap.find(follow->Target);
					follow->Target = target != idRemap.end() ? target->second : InvalidEntityId;
				}
			}
			if (!entity.SocketAttachment)
				continue;
			auto* attachment = loaded.m_Registry.TryGet<SocketAttachmentComponent>(idRemap.at(entity.SavedId));
			if (!attachment)
				continue;
			const auto target = idRemap.find(attachment->Target);
			attachment->Target = target != idRemap.end() ? target->second : InvalidEntityId;
		}

		for (const LoadedEntity& entity : entities)
		{
			if (!entity.Physics)
				continue;
			auto* physics = loaded.m_Registry.TryGet<RigidBodyComponent>(idRemap.at(entity.SavedId));
			if (!physics)
				continue;
			for (PhysicsConstraint& constraint : physics->Constraints)
			{
				auto remapRef = [&](PhysicsBodyRef& ref) {
					if (ref.Entity == InvalidEntityId)
						return;
					const auto found = idRemap.find(ref.Entity);
					ref.Entity = found != idRemap.end() ? found->second : InvalidEntityId;
				};
				remapRef(constraint.BodyA);
				remapRef(constraint.BodyB);
			}
		}

		for (const LoadedEntity& entity : entities)
		{
			if (entity.SavedParent == InvalidEntityId)
				continue;
			loaded.SetParent(idRemap.at(entity.SavedId), idRemap.at(entity.SavedParent));
		}

		m_Registry = std::move(loaded.m_Registry);
		m_Roots = std::move(loaded.m_Roots);
		if (remap)
			*remap = std::move(idRemap);
		return true;
	}

	void Scene::DetachFromParent(EntityId entity)
	{
		auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(entity);
		if (!hierarchy)
			return;

		if (hierarchy->Parent != InvalidEntityId)
		{
			if (auto* parentHierarchy = m_Registry.TryGet<HierarchyComponent>(hierarchy->Parent))
				std::erase(parentHierarchy->Children, entity);
		}
		else
		{
			std::erase(m_Roots, entity);
		}

		hierarchy->Parent = InvalidEntityId;
	}

	bool Scene::IsDescendant(EntityId entity, EntityId ancestor) const
	{
		EntityId current = entity;
		while (current != InvalidEntityId)
		{
			if (current == ancestor)
				return true;
			const auto* hierarchy = m_Registry.TryGet<HierarchyComponent>(current);
			if (!hierarchy)
				break;
			current = hierarchy->Parent;
		}
		return false;
	}
}
