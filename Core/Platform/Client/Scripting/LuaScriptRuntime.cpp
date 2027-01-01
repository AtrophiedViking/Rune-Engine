#include "LuaScriptRuntime.h"
#include "ScriptAsset.h"
#include "../Animation/AnimationSampler.h"
#include "../Animation/RigRuntime.h"
#include "../Character/CharacterRuntime.h"
#include "../ECS/Components.h"
#include "../ECS/TransformUtils.h"
#include "../Input/InputSystem.h"
#include "../Physics/PhysicsWorld.h"
#include "log/log.h"
#include <sol/sol.hpp>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Rune
{
	namespace
	{
		bool ReadTextFile(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return false;
			std::ostringstream stream;
			stream << file.rdbuf();
			out = stream.str();
			return true;
		}
	}

	struct LuaScriptRuntime::Impl
	{
		struct ScriptDef
		{
			sol::table Definition;
			bool Valid = false;
			std::filesystem::path Path;
			std::filesystem::file_time_type Stamp{};
			std::uintmax_t Size = 0;
			bool HasStamp = false;
			std::size_t SourceHash = 0;
		};

		struct ActiveScript
		{
			EntityId Entity = InvalidEntityId;
			AssetId Script = INVALID_ASSET_ID;
			sol::table Instance;
		};

		sol::state State;
		AssetRegistry* Assets = nullptr;
		Scene* ScenePtr = nullptr;
		PhysicsWorld* Physics = nullptr;
		bool Initialized = false;
		bool Playing = false;
		float LastDeltaTime = 0.0f;
		double ElapsedTime = 0.0;
		std::unordered_map<AssetId, ScriptDef> Definitions;
		std::vector<ActiveScript> Active;
		std::string LastError;

		Registry* RegistryGet() const
		{
			return ScenePtr ? &ScenePtr->RegistryGet() : nullptr;
		}

		void LogError(const std::string& scriptName, const std::string& message)
		{
			LastError = message;
			RUNE_ERROR("Lua script '{}': {}", scriptName, message);
		}

		// ---- rune library ---------------------------------------------------

		sol::table VectorTableGet(const glm::vec3& value)
		{
			sol::table table = State.create_table();
			table["x"] = value.x;
			table["y"] = value.y;
			table["z"] = value.z;
			return table;
		}

		sol::table TransformGetTable(EntityId entity, int field)
		{
			Registry* registry = RegistryGet();
			const TransformComponent* transform = registry ? registry->TryGet<TransformComponent>(entity) : nullptr;
			if (!transform)
				return VectorTableGet(glm::vec3(0.0f));
			switch (field)
			{
			case 1: return VectorTableGet(transform->Rotation);
			case 2: return VectorTableGet(transform->Scale);
			default: return VectorTableGet(transform->Position);
			}
		}

		bool TransformSetVector(EntityId entity, int field, float x, float y, float z)
		{
			Registry* registry = RegistryGet();
			TransformComponent* transform = registry ? registry->TryGet<TransformComponent>(entity) : nullptr;
			if (!transform)
				return false;
			const glm::vec3 value(x, y, z);
			switch (field)
			{
			case 1: transform->Rotation = value; break;
			case 2: transform->Scale = value; break;
			default: transform->Position = value; break;
			}
			return true;
		}

		void BindRuneLibrary()
		{
			sol::table rune = State["rune"].get_or_create<sol::table>();
			Impl* self = this;
			rune.set_function("log", [self](const std::string& message) { RUNE_INFO("[Lua] {}", message); });
			rune.set_function("warn", [self](const std::string& message) { RUNE_WARN("[Lua] {}", message); });
			rune.set_function("error", [self](const std::string& message) { RUNE_ERROR("[Lua] {}", message); });
			rune.set_function("getPosition", [self](EntityId e) { return self->TransformGetTable(e, 0); });
			rune.set_function("getRotation", [self](EntityId e) { return self->TransformGetTable(e, 1); });
			rune.set_function("getScale", [self](EntityId e) { return self->TransformGetTable(e, 2); });
			rune.set_function("setPosition", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 0, x, y, z); });
			rune.set_function("setRotation", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 1, x, y, z); });
			rune.set_function("setScale", [self](EntityId e, float x, float y, float z) { return self->TransformSetVector(e, 2, x, y, z); });
			rune.set_function("findEntity", [self](const std::string& name) -> EntityId {
				return self->ScenePtr ? self->ScenePtr->FindByName(name) : InvalidEntityId;
			});
			rune.set_function("getTime", [self]() { return self->ElapsedTime; });
			rune.set_function("getDeltaTime", [self]() { return self->LastDeltaTime; });

			// ---- Input actions ------------------------------------------------
			rune.set_function("getAction", [self](const std::string& name, sol::optional<int> component) {
				return InputSystemGet().ValueGet(name, component.value_or(0));
			});
			rune.set_function("getAxis2D", [self](const std::string& name) {
				float x = 0.0f;
				float y = 0.0f;
				InputSystemGet().Value2DGet(name, x, y);
				sol::table result = self->State.create_table();
				result["x"] = x;
				result["y"] = y;
				return result;
			});
			rune.set_function("actionPressed", [](const std::string& name) {
				return InputSystemGet().PressedGet(name);
			});
			rune.set_function("consumeTrigger", [](const std::string& name) {
				return InputSystemGet().TriggerConsume(name);
			});

			// ---- Animation controller / rig ----------------------------------
			auto animationGet = [self](EntityId entity) -> AnimationComponent* {
				Registry* registry = self->RegistryGet();
				return registry ? registry->TryGet<AnimationComponent>(entity) : nullptr;
			};
			rune.set_function("setAnimParameter", [animationGet](EntityId entity, const std::string& name, float value) {
				AnimationComponent* animation = animationGet(entity);
				return animation && AnimationParameterSet(*animation, name, value);
			});
			rune.set_function("setAnimTrigger", [animationGet](EntityId entity, const std::string& name) {
				AnimationComponent* animation = animationGet(entity);
				return animation && AnimationTriggerFire(*animation, name);
			});
			rune.set_function("setAnimState", [animationGet](EntityId entity, const std::string& state, sol::optional<float> duration) {
				AnimationComponent* animation = animationGet(entity);
				return animation && AnimationStateRequest(*animation, state, duration.value_or(-1.0f));
			});
			rune.set_function("consumeAnimEvent", [self, animationGet](EntityId entity) -> sol::object {
				AnimationComponent* animation = animationGet(entity);
				std::string eventName;
				if (!animation || !AnimationEventConsume(*animation, eventName))
					return sol::nil;
				return sol::make_object(self->State, eventName);
			});
			rune.set_function("consumeAnimEventData", [self, animationGet](EntityId entity) -> sol::object {
				AnimationComponent* animation = animationGet(entity);
				std::string eventName;
				std::string payload;
				if (!animation || !AnimationEventConsumeData(*animation, eventName, payload))
					return sol::nil;
				sol::table result = self->State.create_table();
				result["event"] = eventName;
				result["payload"] = payload;
				return result;
			});
			rune.set_function("setControlTransform", [self](EntityId entity, int slot, const std::string& bone,
				sol::optional<float> px, sol::optional<float> py, sol::optional<float> pz,
				sol::optional<float> rx, sol::optional<float> ry, sol::optional<float> rz) {
				if (!self->ScenePtr || !self->Assets)
					return false;
				return RigControlBoneLocalTransformSet(*self->ScenePtr, *self->Assets, entity, slot, bone,
					glm::vec3(px.value_or(0.0f), py.value_or(0.0f), pz.value_or(0.0f)),
					glm::vec3(rx.value_or(0.0f), ry.value_or(0.0f), rz.value_or(0.0f)),
					glm::vec3(1.0f), px.has_value() || py.has_value() || pz.has_value(),
					rx.has_value() || ry.has_value() || rz.has_value(), false);
			});
			rune.set_function("resetControl", [self](EntityId entity, int slot, const std::string& bone) {
				return self->ScenePtr && self->Assets &&
					RigControlBoneLocalTransformReset(*self->ScenePtr, *self->Assets, entity, slot, bone);
			});
			rune.set_function("getBonePosition", [self](EntityId entity, int slot, const std::string& bone) {
				glm::mat4 world(1.0f);
				const bool ok = self->ScenePtr && self->Assets &&
					RigBoneWorldMatrixGetByName(*self->ScenePtr, *self->Assets, entity, slot, bone, world);
				return ok ? self->VectorTableGet(glm::vec3(world[3])) : self->VectorTableGet(glm::vec3(0.0f));
			});
			rune.set_function("getBoneRotation", [self](EntityId entity, int slot, const std::string& bone) {
				glm::mat4 world(1.0f);
				const bool ok = self->ScenePtr && self->Assets &&
					RigBoneWorldMatrixGetByName(*self->ScenePtr, *self->Assets, entity, slot, bone, world);
				return ok ? self->VectorTableGet(TransformRotationDegreesGet(TransformDecomposeGet(world).Rotation))
					: self->VectorTableGet(glm::vec3(0.0f));
			});
			rune.set_function("getSocketPosition", [self](EntityId entity, int slot, const std::string& socket) {
				glm::mat4 world(1.0f);
				const bool ok = self->ScenePtr && self->Assets &&
					RigSocketWorldMatrixGet(*self->ScenePtr, *self->Assets, entity, slot, socket, world);
				return ok ? self->VectorTableGet(glm::vec3(world[3])) : self->VectorTableGet(glm::vec3(0.0f));
			});
			rune.set_function("getSocketTransform", [self](EntityId entity, int slot, const std::string& socket) {
				glm::mat4 world(1.0f);
				const bool ok = self->ScenePtr && self->Assets &&
					RigSocketWorldMatrixGet(*self->ScenePtr, *self->Assets, entity, slot, socket, world);
				const TransformDecomposition decomposition = TransformDecomposeGet(world);
				sol::table result = self->State.create_table();
				result["position"] = self->VectorTableGet(decomposition.Position);
				result["rotation"] = self->VectorTableGet(TransformRotationDegreesGet(decomposition.Rotation));
				result["scale"] = self->VectorTableGet(decomposition.Scale);
				result["valid"] = ok;
				return result;
			});
			rune.set_function("attachToSocket", [self](EntityId entity, EntityId rigEntity, int slot,
				const std::string& socket, sol::optional<float> ox, sol::optional<float> oy, sol::optional<float> oz,
				sol::optional<float> rx, sol::optional<float> ry, sol::optional<float> rz) {
				if (!self->ScenePtr)
					return false;
				SocketAttachmentComponent attachment;
				attachment.Target = rigEntity;
				attachment.SkeletonSlot = slot;
				attachment.Socket = socket;
				attachment.OffsetPosition = glm::vec3(ox.value_or(0.0f), oy.value_or(0.0f), oz.value_or(0.0f));
				attachment.OffsetRotation = glm::vec3(rx.value_or(0.0f), ry.value_or(0.0f), rz.value_or(0.0f));
				Registry& registry = self->ScenePtr->RegistryGet();
				if (!registry.Alive(entity))
					return false;
				if (auto* existing = registry.TryGet<SocketAttachmentComponent>(entity))
					*existing = attachment;
				else
					registry.Emplace<SocketAttachmentComponent>(entity, attachment);
				return true;
			});

			// ---- Physics ------------------------------------------------------
			rune.set_function("setSolver", [self](EntityId entity, const std::string& name,
				sol::optional<int> enabled, sol::optional<float> strength) {
				if (!self->ScenePtr)
					return false;
				const bool result = RigPhysicsSolverConfigure(*self->ScenePtr, entity, name,
					enabled.value_or(-1), strength.value_or(-1.0f));
				if (result && self->Physics)
					self->Physics->Rebuild(*self->ScenePtr);
				return result;
			});
			rune.set_function("applyImpulse", [self](EntityId entity, int slot, sol::optional<std::string> bone,
				float x, float y, float z) {
				if (!self->Physics || !self->ScenePtr)
					return false;
				int boneIndex = -1;
				if (bone.has_value() && !bone->empty() && self->Assets)
					RigBoneIndexFindByEntity(*self->ScenePtr, *self->Assets, entity, slot, *bone, boneIndex);
				return self->Physics->ImpulseApply(*self->ScenePtr, entity, slot, boneIndex, glm::vec3(x, y, z));
			});
			rune.set_function("getContactCount", [self]() -> int {
				return self->Physics ? static_cast<int>(self->Physics->ContactsGet().size()) : 0;
			});
			rune.set_function("getContact", [self](int index) -> sol::object {
				if (!self->Physics)
					return sol::nil;
				const auto& contacts = self->Physics->ContactsGet();
				if (index < 0 || index >= static_cast<int>(contacts.size()))
					return sol::nil;
				const PhysicsContactEvent& event = contacts[static_cast<std::size_t>(index)];
				sol::table result = self->State.create_table();
				result["entityA"] = event.EntityA;
				result["entityB"] = event.EntityB;
				result["slotA"] = event.SkeletonSlotA;
				result["boneA"] = event.BoneA;
				result["slotB"] = event.SkeletonSlotB;
				result["boneB"] = event.BoneB;
				result["point"] = self->VectorTableGet(event.Point);
				result["normal"] = self->VectorTableGet(event.Normal);
				result["impulse"] = event.Impulse;
				result["sensor"] = event.Sensor;
				return result;
			});
			rune.set_function("moveCharacter", [self](EntityId entity, float x, float y, float z, float dt) {
				return self->Physics && self->ScenePtr &&
					self->Physics->CharacterMove(*self->ScenePtr, entity, glm::vec3(x, y, z), dt);
			});
			rune.set_function("raycast", [self](float ox, float oy, float oz, float dx, float dy, float dz,
				float maxDistance, sol::optional<EntityId> ignoreEntity) -> sol::object {
				if (!self->Physics)
					return sol::nil;
				PhysicsWorld::RaycastHit hit;
				const bool ok = self->Physics->Raycast(glm::vec3(ox, oy, oz), glm::vec3(dx, dy, dz), maxDistance,
					hit, ignoreEntity.value_or(InvalidEntityId));
				if (!ok)
					return sol::nil;
				sol::table result = self->State.create_table();
				result["hit"] = true;
				result["entity"] = hit.Entity;
				result["slot"] = hit.SkeletonSlot;
				result["bone"] = hit.BoneIndex;
				result["point"] = self->VectorTableGet(hit.Point);
				result["normal"] = self->VectorTableGet(hit.Normal);
				result["distance"] = hit.Distance;
				return result;
			});
			rune.set_function("placeFootIK", [self](EntityId entity, int slot, const std::string& footBone,
				const std::string& controlBone, sol::optional<float> maxDistance, sol::optional<float> groundOffset) {
				return self->Physics && self->ScenePtr && self->Assets &&
					RigFootPlacementSolve(*self->ScenePtr, *self->Assets, *self->Physics, entity, slot,
						footBone, controlBone, maxDistance.value_or(2.0f), groundOffset.value_or(0.0f));
			});
			rune.set_function("sphereCast", [self](float ox, float oy, float oz, float radius,
				float dx, float dy, float dz, float maxDistance, sol::optional<EntityId> ignoreEntity) -> sol::object {
				if (!self->Physics)
					return sol::nil;
				PhysicsWorld::RaycastHit hit;
				if (!self->Physics->SphereCast(glm::vec3(ox, oy, oz), radius,
					glm::vec3(dx, dy, dz), maxDistance, hit, ignoreEntity.value_or(InvalidEntityId)))
					return sol::nil;
				sol::table result = self->State.create_table();
				result["entity"] = hit.Entity;
				result["point"] = self->VectorTableGet(hit.Point);
				result["normal"] = self->VectorTableGet(hit.Normal);
				result["distance"] = hit.Distance;
				return result;
			});
			rune.set_function("capsuleCast", [self](float ox, float oy, float oz, float radius, float height,
				float dx, float dy, float dz, float maxDistance, sol::optional<EntityId> ignoreEntity) -> sol::object {
				if (!self->Physics)
					return sol::nil;
				PhysicsWorld::RaycastHit hit;
				if (!self->Physics->CapsuleCast(glm::vec3(ox, oy, oz), radius, height,
					glm::vec3(dx, dy, dz), maxDistance, hit, ignoreEntity.value_or(InvalidEntityId)))
					return sol::nil;
				sol::table result = self->State.create_table();
				result["entity"] = hit.Entity;
				result["point"] = self->VectorTableGet(hit.Point);
				result["normal"] = self->VectorTableGet(hit.Normal);
				result["distance"] = hit.Distance;
				return result;
			});
			rune.set_function("overlapSphere", [self](float ox, float oy, float oz, float radius,
				sol::optional<EntityId> ignoreEntity) -> sol::table {
				sol::table result = self->State.create_table();
				std::vector<EntityId> entities;
				if (self->Physics)
					self->Physics->OverlapSphere(glm::vec3(ox, oy, oz), radius, entities,
						ignoreEntity.value_or(InvalidEntityId));
				for (std::size_t i = 0; i < entities.size(); ++i)
					result[i + 1] = entities[i];
				return result;
			});

			// ---- Character controller ---------------------------------------
			rune.set_function("setCharacterInput", [self](EntityId entity, float moveX, float moveY,
				sol::optional<bool> jump) {
				return self->ScenePtr && CharacterInputSet(*self->ScenePtr, entity, moveX, moveY,
					jump.value_or(false));
			});
			rune.set_function("jumpCharacter", [self](EntityId entity) {
				return self->ScenePtr && CharacterJumpRequest(*self->ScenePtr, entity);
			});
			rune.set_function("teleportCharacter", [self](EntityId entity, float x, float y, float z) {
				return self->ScenePtr && self->Physics &&
					CharacterTeleport(*self->ScenePtr, *self->Physics, entity, glm::vec3(x, y, z));
			});
			rune.set_function("emitAnimEvent", [self](EntityId entity, const std::string& name,
				sol::optional<std::string> payload) {
				if (!self->ScenePtr)
					return false;
				auto* animation = self->ScenePtr->RegistryGet().TryGet<AnimationComponent>(entity);
				return animation && AnimationEventEmit(*animation, name, payload.value_or(""));
			});
			rune.set_function("consumeAnimEventRecord", [self](EntityId entity) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				auto* animation = self->ScenePtr->RegistryGet().TryGet<AnimationComponent>(entity);
				if (!animation)
					return sol::nil;
				AnimationEventRecord record;
				if (!AnimationEventConsumeRecord(*animation, record))
					return sol::nil;
				sol::table result = self->State.create_table();
				result["event"] = record.Name;
				result["payload"] = record.Payload;
				result["payloadType"] = static_cast<int>(record.PayloadType);
				result["priority"] = record.Priority;
				result["source"] = static_cast<int>(record.Source);
				result["sourceLabel"] = record.SourceLabel;
				return result;
			});
			rune.set_function("getAnimEventTrace", [self](EntityId entity, sol::optional<int> limit) -> sol::table {
				sol::table result = self->State.create_table();
				if (!self->ScenePtr)
					return result;
				const auto* animation = self->ScenePtr->RegistryGet().TryGet<AnimationComponent>(entity);
				if (!animation)
					return result;
				const int maxEntries = limit.value_or(16);
				const int total = static_cast<int>(animation->EventTrace.size());
				const int count = (std::min)((std::max)(0, maxEntries), total);
				for (int index = 0; index < count; ++index)
				{
					const AnimationEventRecord& record =
						animation->EventTrace[static_cast<std::size_t>(total - 1 - index)];
					sol::table entry = self->State.create_table();
					entry["event"] = record.Name;
					entry["payload"] = record.Payload;
					entry["payloadType"] = static_cast<int>(record.PayloadType);
					entry["priority"] = record.Priority;
					entry["sequence"] = record.Sequence;
					entry["source"] = static_cast<int>(record.Source);
					entry["sourceLabel"] = record.SourceLabel;
					entry["consumed"] = record.Consumed;
					result[index + 1] = entry;
				}
				return result;
			});
			rune.set_function("getAnimEventIssues", [self](EntityId entity) -> sol::table {
				sol::table result = self->State.create_table();
				if (!self->ScenePtr)
					return result;
				const auto* animation = self->ScenePtr->RegistryGet().TryGet<AnimationComponent>(entity);
				if (!animation)
					return result;
				std::vector<std::string> issues;
				AnimationEventGraphValidate(*animation, issues);
				for (std::size_t index = 0; index < issues.size(); ++index)
					result[index + 1] = issues[index];
				return result;
			});
			rune.set_function("getFootIkCount", [self](EntityId entity) {
				return self->ScenePtr ? CharacterFootIkCount(*self->ScenePtr, entity) : 0;
			});
			rune.set_function("getFootIk", [self](EntityId entity, int index) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				const CharacterFootIkConfig* foot = CharacterFootIkConfigGet(*self->ScenePtr, entity, index);
				if (!foot)
					return sol::nil;
				sol::table result = self->State.create_table();
				result["name"] = foot->Name;
				result["enabled"] = foot->Enabled;
				result["footBone"] = foot->FootBone;
				result["controlBone"] = foot->ControlBone;
				result["chainRootBone"] = foot->ChainRootBone;
				result["raycastDistance"] = foot->RaycastDistance;
				result["groundOffset"] = foot->GroundOffset;
				result["weight"] = foot->Weight;
				result["alignToGround"] = foot->AlignToGround;
				return result;
			});
			rune.set_function("setFootIk", [self](EntityId entity, int index, sol::table values) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				CharacterFootIkConfig config;
				const CharacterFootIkConfig* existing = CharacterFootIkConfigGet(*self->ScenePtr, entity, index);
				if (existing)
					config = *existing;
				else if (index == CharacterFootIkCount(*self->ScenePtr, entity))
					config.Name = "Foot " + std::to_string(index + 1);
				else
					return sol::nil;
				if (sol::optional<std::string> value = values["name"]; value)
					config.Name = *value;
				if (sol::optional<bool> value = values["enabled"]; value)
					config.Enabled = *value;
				if (sol::optional<std::string> value = values["footBone"]; value)
					config.FootBone = *value;
				if (sol::optional<std::string> value = values["controlBone"]; value)
					config.ControlBone = *value;
				if (sol::optional<std::string> value = values["chainRootBone"]; value)
					config.ChainRootBone = *value;
				if (sol::optional<float> value = values["raycastDistance"]; value)
					config.RaycastDistance = *value;
				if (sol::optional<float> value = values["groundOffset"]; value)
					config.GroundOffset = *value;
				if (sol::optional<float> value = values["weight"]; value)
					config.Weight = *value;
				if (sol::optional<bool> value = values["alignToGround"]; value)
					config.AlignToGround = *value;
				const int stored = CharacterFootIkConfigSet(*self->ScenePtr, entity, index, config);
				return stored >= 0 ? sol::make_object(self->State, stored) : sol::nil;
			});
			rune.set_function("removeFootIk", [self](EntityId entity, int index) {
				return self->ScenePtr && CharacterFootIkRemove(*self->ScenePtr, entity, index);
			});
			rune.set_function("getFootIkState", [self](EntityId entity, int index) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				CharacterFootIkState state;
				if (!CharacterFootIkStateGet(*self->ScenePtr, entity, index, state))
					return sol::nil;
				sol::table result = self->State.create_table();
				result["grounded"] = state.Grounded;
				result["applied"] = state.Applied;
				result["weight"] = state.Weight;
				result["groundPoint"] = self->VectorTableGet(state.GroundPoint);
				result["groundNormal"] = self->VectorTableGet(state.GroundNormal);
				return result;
			});
			rune.set_function("getCharacterState", [self](EntityId entity) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				const auto* character = self->ScenePtr->RegistryGet().TryGet<CharacterControllerComponent>(entity);
				if (!character)
					return sol::nil;
				sol::table result = self->State.create_table();
				result["grounded"] = character->Grounded;
				result["steep"] = character->OnSteepSlope;
				result["wall"] = character->WallHit;
				result["crouching"] = character->Crouching;
				result["jumping"] = character->Jumping;
				result["jumpCount"] = character->JumpCount;
				result["velocity"] = self->VectorTableGet(character->Velocity);
				result["groundNormal"] = self->VectorTableGet(character->GroundNormal);
				result["groundVelocity"] = self->VectorTableGet(character->GroundVelocity);
				result["groundAngularVelocity"] = self->VectorTableGet(character->GroundAngularVelocity);
				result["groundFriction"] = character->GroundFriction;
				result["surface"] = character->GroundSurface;
				result["groundEntity"] = character->GroundEntity;
				result["lastInteractEntity"] = character->LastInteractEntity;
				result["movementMode"] = static_cast<int>(character->MovementMode);
				result["sliding"] = character->Sliding;
				result["crouchBlocked"] = character->CrouchBlocked;
				result["dropThrough"] = character->DropThroughTimer;
				result["footIkCount"] = static_cast<int>(character->FootIkEntries.size());
				return result;
			});
			rune.set_function("setCharacterMovementMode", [self](EntityId entity, int mode) {
				return self->ScenePtr && CharacterMovementModeSet(*self->ScenePtr, entity,
					static_cast<CharacterMovementMode>(glm::clamp(mode, 0, 4)));
			});
			rune.set_function("dropThroughCharacter", [self](EntityId entity) {
				return self->ScenePtr && CharacterDropThroughRequest(*self->ScenePtr, entity);
			});
			rune.set_function("addCharacterVelocity", [self](EntityId entity, float x, float y, float z) {
				return self->ScenePtr && CharacterExternalVelocityAdd(*self->ScenePtr, entity,
					glm::vec3(x, y, z));
			});
			rune.set_function("shakeCharacterCamera", [self](EntityId entity, float amplitude, float duration) {
				if (!self->ScenePtr)
					return false;
				CharacterCameraShakeAdd(*self->ScenePtr, entity, amplitude, duration);
				return true;
			});
			rune.set_function("hitReactionCharacter", [self](EntityId entity, float ix, float iy, float iz,
				sol::optional<std::string> solverName) {
				return self->ScenePtr && self->Physics &&
					CharacterHitReactionApply(*self->ScenePtr, *self->Physics, entity,
						glm::vec3(ix, iy, iz), solverName.value_or(""));
			});
			rune.set_function("getUpCharacter", [self](EntityId entity, sol::optional<std::string> solverName) {
				return self->ScenePtr && CharacterGetUp(*self->ScenePtr, entity, solverName.value_or(""));
			});
			rune.set_function("saveCharacterPreset", [self](EntityId entity, const std::string& path) {
				if (!self->ScenePtr)
					return false;
				CharacterPresetConfig preset;
				return CharacterPresetCapture(*self->ScenePtr, entity, preset) &&
					CharacterPresetSaveFile(path, preset);
			});
			rune.set_function("loadCharacterPreset", [self](EntityId entity, const std::string& path) {
				if (!self->ScenePtr)
					return false;
				CharacterPresetConfig preset;
				return CharacterPresetLoadFile(path, preset) &&
					CharacterPresetApply(*self->ScenePtr, entity, preset);
			});
			rune.set_function("consumeCharacterEvent", [self](EntityId entity) -> sol::object {
				if (!self->ScenePtr)
					return sol::nil;
				std::string eventName;
				if (!CharacterEventConsume(*self->ScenePtr, entity, eventName))
					return sol::nil;
				return sol::make_object(self->State, eventName);
			});
			rune.set_function("setCharacterUseInput", [self](EntityId entity, bool enabled) {
				if (!self->ScenePtr)
					return false;
				auto* character = self->ScenePtr->RegistryGet().TryGet<CharacterControllerComponent>(entity);
				if (!character)
					return false;
				character->UseInput = enabled;
				return true;
			});
			rune.set_function("setupCharacter", [self](EntityId entity, sol::optional<int> preset) {
				if (!self->ScenePtr || !self->Assets)
					return false;
				const auto selected = static_cast<CharacterPreset>(glm::clamp(preset.value_or(0), 0, 2));
				std::string report;
				const bool ok = CharacterSetupEntity(*self->ScenePtr, *self->Assets, entity, report, selected);
				if (ok && self->Physics)
					self->Physics->Rebuild(*self->ScenePtr);
				if (!report.empty())
					RUNE_INFO("[Lua] Character setup: {}", report);
				return ok;
			});

			// ---- Input contexts / rebinding ---------------------------------
			rune.set_function("setInputContext", [](const std::string& name, bool enabled) {
				return InputSystemGet().ContextSetEnabled(name, enabled);
			});
			rune.set_function("isInputContextEnabled", [](const std::string& name) {
				return InputSystemGet().ContextEnabledGet(name);
			});
			rune.set_function("setActionEnabled", [](const std::string& name, bool enabled) {
				return InputSystemGet().ActionEnabledSet(name, enabled);
			});
			rune.set_function("rebindAction", [](const std::string& name, int bindingIndex, int sourceType,
				int code, sol::optional<int> component) {
				const int clampedType = glm::clamp(sourceType, 0,
					static_cast<int>(InputSourceType::MouseAxis));
				return InputSystemGet().ActionRebind(name, bindingIndex,
					static_cast<InputSourceType>(clampedType), code, component.value_or(0));
			});
			rune.set_function("setInputDeviceProfile", [](const std::string& profile) {
				return InputSystemGet().DeviceProfileSet(profile);
			});
			rune.set_function("getBindingConflict", [](const std::string& name, int bindingIndex) {
				return InputSystemGet().BindingConflictActionGet(name, bindingIndex);
			});
		}

		// ---- Compilation ----------------------------------------------------

		bool Compile(const std::string& source, const std::string& scriptName, sol::table& outTable, std::string& error)
		{
			sol::load_result loaded = State.load(source, "@" + scriptName);
			if (!loaded.valid())
			{
				sol::error parseError = loaded;
				error = parseError.what();
				return false;
			}
			sol::protected_function chunk = loaded;
			sol::environment env(State, sol::create, State.globals());
			env["__scriptName"] = scriptName;
			sol::set_environment(env, chunk);

			sol::protected_function_result result = chunk();
			if (!result.valid())
			{
				sol::error runtimeError = result;
				error = runtimeError.what();
				return false;
			}

			sol::object returned = result;
			if (returned.get_type() == sol::type::table)
			{
				outTable = returned.as<sol::table>();
				return true;
			}

			// Also accept scripts that define lifecycle functions as globals in their chunk.
			sol::table fallback = State.create_table();
			bool any = false;
			for (const char* name : { "onStart", "onUpdate", "onDestroy" })
			{
				sol::object function = env[name];
				if (function.get_type() == sol::type::function)
				{
					fallback[name] = function;
					any = true;
				}
			}
			if (!any)
			{
				error = "script must return a table with onStart/onUpdate/onDestroy functions";
				return false;
			}
			outTable = fallback;
			return true;
		}

		void CallLifecycle(const sol::table& definition, const char* functionName, sol::table& instance,
			const std::string& scriptName, float deltaTime, bool passDeltaTime)
		{
			sol::object functionObject = definition[functionName];
			if (functionObject.get_type() != sol::type::function)
				return;
			sol::protected_function function = functionObject.as<sol::protected_function>();
			sol::protected_function_result result = passDeltaTime
				? function(instance, deltaTime)
				: function(instance);
			if (!result.valid())
			{
				sol::error error = result;
				LogError(scriptName, std::string(functionName) + ": " + error.what());
			}
		}

		// ---- Definitions ----------------------------------------------------

		ScriptDef* DefinitionGet(AssetId id)
		{
			const auto it = Definitions.find(id);
			return it != Definitions.end() ? &it->second : nullptr;
		}

		void DestroyInstancesForScript(AssetId id)
		{
			for (std::size_t i = Active.size(); i-- > 0;)
			{
				if (Active[i].Script != id)
					continue;
				DestroyInstanceAt(i);
			}
		}

		void DestroyInstanceAt(std::size_t index)
		{
			ActiveScript& active = Active[index];
			if (ScriptDef* definition = DefinitionGet(active.Script); definition && definition->Valid)
			{
				const std::string name = ScriptNameGet(active.Script);
				CallLifecycle(definition->Definition, "onDestroy", active.Instance, name, 0.0f, false);
			}
			Active.erase(Active.begin() + static_cast<std::ptrdiff_t>(index));
		}

		void DestroyAllInstances()
		{
			for (std::size_t i = Active.size(); i-- > 0;)
				DestroyInstanceAt(i);
		}

		std::string ScriptNameGet(AssetId id) const
		{
			if (const ScriptAsset* script = Assets ? Assets->ScriptTryGet(id) : nullptr)
				return script->Name;
			return "Script #" + std::to_string(id);
		}

		// Loads or recompiles a script definition when its source or file stamp
		// changed. Successful recompiles restart that script's active instances.
		void EnsureDefinition(AssetId id)
		{
			if (!Assets || !Initialized)
				return;
			const ScriptAsset* script = Assets->ScriptTryGet(id);
			if (!script)
			{
				DestroyInstancesForScript(id);
				Definitions.erase(id);
				return;
			}

			const std::filesystem::path path = script->SourcePath;
			std::filesystem::file_time_type stamp{};
			std::uintmax_t size = 0;
			bool hasStamp = false;
			std::string source;
			if (!path.empty())
			{
				std::error_code ec;
				stamp = std::filesystem::last_write_time(path, ec);
				if (!ec)
				{
					size = std::filesystem::file_size(path, ec);
					if (!ec)
						hasStamp = true;
				}
			}

			// Prefer the file on disk (the hot-reload source of truth); fall back to
			// the in-memory editor source for scripts not yet written.
			if (hasStamp && !ReadTextFile(path, source))
				hasStamp = false;
			if (!hasStamp)
				source = script->Source;

			const std::size_t sourceHash = std::hash<std::string>{}(source);
			ScriptDef* existing = DefinitionGet(id);
			if (existing && existing->HasStamp == hasStamp && existing->Stamp == stamp &&
				existing->Size == size && existing->SourceHash == sourceHash)
				return;

			sol::table definitionTable;
			std::string error;
			const std::string scriptName = script->Name;
			const bool compiled = Compile(source, scriptName, definitionTable, error);
			if (!compiled)
			{
				LogError(scriptName, error);
				if (existing && existing->Valid)
				{
					// Keep the last good version running while the file is broken.
					existing->Path = path;
					existing->Stamp = stamp;
					existing->Size = size;
					existing->HasStamp = hasStamp;
					existing->SourceHash = sourceHash;
					return;
				}
				ScriptDef failed;
				failed.Valid = false;
				failed.Path = path;
				failed.Stamp = stamp;
				failed.Size = size;
				failed.HasStamp = hasStamp;
				failed.SourceHash = sourceHash;
				Definitions[id] = std::move(failed);
				return;
			}

			const bool hadInstances = std::any_of(Active.begin(), Active.end(),
				[&](const ActiveScript& entry) { return entry.Script == id; });
			if (hadInstances)
				DestroyInstancesForScript(id);

			ScriptDef definition;
			definition.Definition = definitionTable;
			definition.Valid = true;
			definition.Path = path;
			definition.Stamp = stamp;
			definition.Size = size;
			definition.HasStamp = hasStamp;
			definition.SourceHash = sourceHash;
			Definitions[id] = std::move(definition);
			LastError.clear();
			RUNE_INFO("Lua script '{}' loaded{}", scriptName, hasStamp ? " from " + path.filename().string() : "");
		}

		void RefreshChangedScripts()
		{
			std::vector<AssetId> ids;
			ids.reserve(Definitions.size());
			for (const auto& entry : Definitions)
				ids.push_back(entry.first);
			for (const AssetId id : ids)
				EnsureDefinition(id);
		}

		// ---- Play session ---------------------------------------------------

		void Reconcile()
		{
			if (!Playing || !ScenePtr || !Assets)
				return;
			Registry& registry = ScenePtr->RegistryGet();

			std::vector<std::pair<EntityId, AssetId>> desired;
			registry.EachEntity([&](EntityId entity) {
				const ScriptComponent* scripts = registry.TryGet<ScriptComponent>(entity);
				if (!scripts)
					return;
				for (const AssetId scriptId : scripts->Scripts)
				{
					if (scriptId != INVALID_ASSET_ID && Assets->ScriptTryGet(scriptId))
						desired.emplace_back(entity, scriptId);
				}
			});

			for (const auto& entry : desired)
				EnsureDefinition(entry.second);

			const auto wanted = [&](EntityId entity, AssetId scriptId) {
				return std::any_of(desired.begin(), desired.end(),
					[&](const std::pair<EntityId, AssetId>& entry) { return entry.first == entity && entry.second == scriptId; });
			};
			for (std::size_t i = Active.size(); i-- > 0;)
			{
				if (!wanted(Active[i].Entity, Active[i].Script))
					DestroyInstanceAt(i);
			}
			for (const auto& entry : desired)
			{
				const bool active = std::any_of(Active.begin(), Active.end(),
					[&](const ActiveScript& instance) { return instance.Entity == entry.first && instance.Script == entry.second; });
				if (active)
					continue;
				ScriptDef* definition = DefinitionGet(entry.second);
				if (!definition || !definition->Valid)
					continue;
				ActiveScript instance;
				instance.Entity = entry.first;
				instance.Script = entry.second;
				instance.Instance = State.create_table();
				instance.Instance["entity"] = entry.first;
				instance.Instance["script"] = ScriptNameGet(entry.second);
				Active.push_back(instance);
				CallLifecycle(definition->Definition, "onStart", Active.back().Instance, ScriptNameGet(entry.second), 0.0f, false);
			}
		}
	};

	LuaScriptRuntime::LuaScriptRuntime()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	LuaScriptRuntime::~LuaScriptRuntime()
	{
		Shutdown();
	}

	void LuaScriptRuntime::Initialize(AssetRegistry* assets)
	{
		m_Impl->Assets = assets;
		if (m_Impl->Initialized)
			return;
		m_Impl->State.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table,
			sol::lib::utf8, sol::lib::coroutine, sol::lib::os);
		m_Impl->BindRuneLibrary();
		m_Impl->Initialized = true;
	}

	void LuaScriptRuntime::Shutdown()
	{
		if (!m_Impl || !m_Impl->Initialized)
			return;
		EndPlay();
		m_Impl->Definitions.clear();
		m_Impl->Initialized = false;
	}

	bool LuaScriptRuntime::IsInitialized() const
	{
		return m_Impl && m_Impl->Initialized;
	}

	void LuaScriptRuntime::BeginPlay(Scene& scene)
	{
		if (!m_Impl || !m_Impl->Initialized)
			return;
		EndPlay();
		m_Impl->ScenePtr = &scene;
		m_Impl->Playing = true;
		m_Impl->LastDeltaTime = 0.0f;
		m_Impl->ElapsedTime = 0.0;
		m_Impl->Definitions.clear();
		m_Impl->Reconcile();
	}

	void LuaScriptRuntime::EndPlay()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyAllInstances();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
	}

	void LuaScriptRuntime::Update(Scene& scene, float deltaTime)
	{
		if (!m_Impl || !m_Impl->Playing)
			return;
		m_Impl->ScenePtr = &scene;
		m_Impl->LastDeltaTime = deltaTime;
		m_Impl->ElapsedTime += deltaTime;
		m_Impl->RefreshChangedScripts();
		m_Impl->Reconcile();

		const std::size_t count = m_Impl->Active.size();
		for (std::size_t i = 0; i < count && i < m_Impl->Active.size(); ++i)
		{
			Impl::ActiveScript& active = m_Impl->Active[i];
			Impl::ScriptDef* definition = m_Impl->DefinitionGet(active.Script);
			if (!definition || !definition->Valid)
				continue;
			m_Impl->CallLifecycle(definition->Definition, "onUpdate", active.Instance,
				m_Impl->ScriptNameGet(active.Script), deltaTime, true);
		}
	}

	bool LuaScriptRuntime::IsPlaying() const
	{
		return m_Impl && m_Impl->Playing;
	}

	void LuaScriptRuntime::SetPhysicsWorld(PhysicsWorld* physics)
	{
		if (m_Impl)
			m_Impl->Physics = physics;
	}

	void LuaScriptRuntime::ReloadAll()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyAllInstances();
		m_Impl->Definitions.clear();
		if (m_Impl->Playing)
			m_Impl->Reconcile();
	}

	std::string LuaScriptRuntime::LastErrorGet() const
	{
		return m_Impl ? m_Impl->LastError : std::string();
	}
}
