#include "GameplayModule.h"
#include "../Application-Client.h"
#include "../Animation/AnimationSampler.h"
#include "../Animation/RigRuntime.h"
#include "../Character/CharacterRuntime.h"
#include "../Assets/AssetRegistry.h"
#include "../Assets/ProjectFile.h"
#include "../ECS/Components.h"
#include "../ECS/TransformUtils.h"
#include "../Input/InputSystem.h"
#include "../Physics/PhysicsWorld.h"
#include "Platform/RunePlatform.h"
#include "log/log.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>

#if defined(_WIN32)
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#else
	#include <dlfcn.h>
#endif

namespace Rune
{
	namespace
	{
		std::string ModuleLoadErrorGet()
		{
#if defined(_WIN32)
			return "Win32 error " + std::to_string(GetLastError());
#else
			const char* error = dlerror();
			return error ? error : "unknown";
#endif
		}
	}

	struct GameplayModule::Impl
	{
		struct LoadedModule
		{
			void* Handle = nullptr;
			const RuneGameplayModule* Api = nullptr;
			std::filesystem::path TempPath;
		};

		struct ActiveBehavior
		{
			EntityId Entity = InvalidEntityId;
			std::string Name;
		};

		std::filesystem::path DllPath;
		std::filesystem::file_time_type Stamp{};
		std::uintmax_t Size = 0;
		bool HasStamp = false;
		std::filesystem::file_time_type PendingStamp{};
		std::uintmax_t PendingSize = 0;
		std::chrono::steady_clock::time_point PendingSince{};
		bool HasPending = false;
		LoadedModule Current;
		RuneGameplayHost Host{};
		std::uint32_t TempCounter = 0;

		Scene* ScenePtr = nullptr;
		PhysicsWorld* Physics = nullptr;
		bool Playing = false;
		double Time = 0.0;
		std::vector<ActiveBehavior> Active;
		std::string LastError;

		// ---- Host callbacks -------------------------------------------------

		static Impl* ImplGet(const RuneGameplayHost* Host)
		{
			return Host ? static_cast<Impl*>(Host->UserData) : nullptr;
		}

		static void LogCallback(int level, const char* message)
		{
			const char* text = message ? message : "";
			if (level >= RUNE_GAMEPLAY_LOG_ERROR)
			{
				RUNE_ERROR("Gameplay: {}", text);
			}
			else if (level == RUNE_GAMEPLAY_LOG_WARN)
			{
				RUNE_WARN("Gameplay: {}", text);
			}
			else
			{
				RUNE_INFO("Gameplay: {}", text);
			}
		}

		// The C ABI callbacks do not carry UserData for transform calls, so route
		// them through a static host pointer set while a module is loaded.
		static RuneGameplayHost* g_CurrentHost;

		static int HostTransformGet(EntityId entity, float outPosition[3], float outRotation[3], float outScale[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			Registry& registry = impl->ScenePtr->RegistryGet();
			const TransformComponent* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return 0;
			if (outPosition)
			{
				outPosition[0] = transform->Position.x;
				outPosition[1] = transform->Position.y;
				outPosition[2] = transform->Position.z;
			}
			if (outRotation)
			{
				outRotation[0] = transform->Rotation.x;
				outRotation[1] = transform->Rotation.y;
				outRotation[2] = transform->Rotation.z;
			}
			if (outScale)
			{
				outScale[0] = transform->Scale.x;
				outScale[1] = transform->Scale.y;
				outScale[2] = transform->Scale.z;
			}
			return 1;
		}

		static int HostTransformSet(EntityId entity, const float inPosition[3], const float inRotation[3], const float inScale[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			Registry& registry = impl->ScenePtr->RegistryGet();
			TransformComponent* transform = registry.TryGet<TransformComponent>(entity);
			if (!transform)
				return 0;
			if (inPosition)
				transform->Position = glm::vec3(inPosition[0], inPosition[1], inPosition[2]);
			if (inRotation)
				transform->Rotation = glm::vec3(inRotation[0], inRotation[1], inRotation[2]);
			if (inScale)
				transform->Scale = glm::vec3(inScale[0], inScale[1], inScale[2]);
			return 1;
		}

		static int HostEntityFind(const char* name, EntityId* outEntity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !name || !outEntity)
				return 0;
			const EntityId entity = impl->ScenePtr->FindByName(name);
			*outEntity = entity;
			return entity != InvalidEntityId ? 1 : 0;
		}

		static double HostTimeGet()
		{
			Impl* impl = ImplGet(g_CurrentHost);
			return impl ? impl->Time : 0.0;
		}

		static float HostInputActionGet(const char* name, int component)
		{
			return name ? InputSystemGet().ValueGet(name, component) : 0.0f;
		}

		static int HostInputActionPressed(const char* name)
		{
			return name && InputSystemGet().PressedGet(name) ? 1 : 0;
		}

		static int HostInputConsumeTrigger(const char* name)
		{
			return name && InputSystemGet().TriggerConsume(name) ? 1 : 0;
		}

		static AnimationComponent* AnimationGet(Impl* impl, EntityId entity)
		{
			if (!impl || !impl->ScenePtr)
				return nullptr;
			return impl->ScenePtr->RegistryGet().TryGet<AnimationComponent>(entity);
		}

		static int HostAnimationParameterSet(EntityId entity, const char* name, float value)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			return animation && name && AnimationParameterSet(*animation, name, value) ? 1 : 0;
		}

		static int HostAnimationStateSet(EntityId entity, const char* state, float duration)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			return animation && state && AnimationStateRequest(*animation, state, duration) ? 1 : 0;
		}

		static int HostAnimationTriggerFire(EntityId entity, const char* name)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			return animation && name && AnimationTriggerFire(*animation, name) ? 1 : 0;
		}

		static int HostAnimationEventConsume(EntityId entity, char* outEvent, int outSize)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			std::string eventName;
			if (!animation || !AnimationEventConsume(*animation, eventName))
				return 0;
			if (outEvent && outSize > 0)
			{
				const std::size_t copyLength = (std::min)(eventName.size(), static_cast<std::size_t>(outSize - 1));
				std::memcpy(outEvent, eventName.data(), copyLength);
				outEvent[copyLength] = '\0';
			}
			return 1;
		}

		static void CopyHostString(char* destination, int destinationSize, const std::string& source)
		{
			if (!destination || destinationSize <= 0)
				return;
			const std::size_t length = (std::min)(source.size(), static_cast<std::size_t>(destinationSize - 1));
			std::memcpy(destination, source.data(), length);
			destination[length] = '\0';
		}

		static int HostAnimationEventEmit(EntityId entity, const char* name, const char* payload)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			return animation && name && AnimationEventEmit(*animation, name, payload ? payload : "") ? 1 : 0;
		}

		static int HostAnimationEventConsumeRecord(EntityId entity, char* outEvent, int eventSize,
			char* outPayload, int payloadSize, int* outType, int* outPriority, int* outSource)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			AnimationEventRecord record;
			if (!animation || !AnimationEventConsumeRecord(*animation, record))
				return 0;
			CopyHostString(outEvent, eventSize, record.Name);
			CopyHostString(outPayload, payloadSize, record.Payload);
			if (outType) *outType = static_cast<int>(record.PayloadType);
			if (outPriority) *outPriority = record.Priority;
			if (outSource) *outSource = static_cast<int>(record.Source);
			return 1;
		}

		static int HostControlBoneSetLocal(EntityId entity, int skeletonSlot, const char* bone,
			const float position[3], const float rotationDegrees[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !bone)
				return 0;
			const AssetRegistry& assets = Application::Get().AssetRegistryGet();
			const glm::vec3 pos = position ? glm::vec3(position[0], position[1], position[2]) : glm::vec3(0.0f);
			const glm::vec3 rot = rotationDegrees
				? glm::vec3(rotationDegrees[0], rotationDegrees[1], rotationDegrees[2]) : glm::vec3(0.0f);
			return RigControlBoneLocalTransformSet(*impl->ScenePtr, assets, entity, skeletonSlot, bone,
				pos, rot, glm::vec3(1.0f), position != nullptr, rotationDegrees != nullptr, false) ? 1 : 0;
		}

		static int HostBoneWorldGet(EntityId entity, int skeletonSlot, const char* bone,
			float outPosition[3], float outRotationDegrees[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !bone)
				return 0;
			const AssetRegistry& assets = Application::Get().AssetRegistryGet();
			glm::mat4 world(1.0f);
			if (!RigBoneWorldMatrixGetByName(*impl->ScenePtr, assets, entity, skeletonSlot, bone, world))
				return 0;
			const TransformDecomposition decomposition = TransformDecomposeGet(world);
			if (outPosition)
			{
				outPosition[0] = decomposition.Position.x;
				outPosition[1] = decomposition.Position.y;
				outPosition[2] = decomposition.Position.z;
			}
			if (outRotationDegrees)
			{
				const glm::vec3 rotation = TransformRotationDegreesGet(decomposition.Rotation);
				outRotationDegrees[0] = rotation.x;
				outRotationDegrees[1] = rotation.y;
				outRotationDegrees[2] = rotation.z;
			}
			return 1;
		}

		static int HostSocketGet(EntityId entity, int skeletonSlot, const char* socket,
			float outPosition[3], float outRotationDegrees[3], float outScale[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !socket)
				return 0;
			const AssetRegistry& assets = Application::Get().AssetRegistryGet();
			glm::mat4 world(1.0f);
			if (!RigSocketWorldMatrixGet(*impl->ScenePtr, assets, entity, skeletonSlot, socket, world))
				return 0;
			const TransformDecomposition decomposition = TransformDecomposeGet(world);
			const glm::vec3 rotation = TransformRotationDegreesGet(decomposition.Rotation);
			if (outPosition)
			{
				outPosition[0] = decomposition.Position.x;
				outPosition[1] = decomposition.Position.y;
				outPosition[2] = decomposition.Position.z;
			}
			if (outRotationDegrees)
			{
				outRotationDegrees[0] = rotation.x;
				outRotationDegrees[1] = rotation.y;
				outRotationDegrees[2] = rotation.z;
			}
			if (outScale)
			{
				outScale[0] = decomposition.Scale.x;
				outScale[1] = decomposition.Scale.y;
				outScale[2] = decomposition.Scale.z;
			}
			return 1;
		}

		static int HostSocketAttach(EntityId entity, EntityId rigEntity, int skeletonSlot, const char* socket,
			const float offsetPosition[3], const float offsetRotationDegrees[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !socket || !impl->ScenePtr->RegistryGet().Alive(entity))
				return 0;
			SocketAttachmentComponent attachment;
			attachment.Target = rigEntity;
			attachment.SkeletonSlot = skeletonSlot;
			attachment.Socket = socket;
			if (offsetPosition)
				attachment.OffsetPosition = glm::vec3(offsetPosition[0], offsetPosition[1], offsetPosition[2]);
			if (offsetRotationDegrees)
				attachment.OffsetRotation = glm::vec3(offsetRotationDegrees[0], offsetRotationDegrees[1], offsetRotationDegrees[2]);
			auto& registry = impl->ScenePtr->RegistryGet();
			if (auto* existing = registry.TryGet<SocketAttachmentComponent>(entity))
				*existing = attachment;
			else
				registry.Emplace<SocketAttachmentComponent>(entity, attachment);
			return 1;
		}

		static int HostPhysicsSolverSet(EntityId entity, const char* solverName, int enabled, float strength)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			if (!solverName)
				solverName = "";
			const bool changed = RigPhysicsSolverConfigure(*impl->ScenePtr, entity, solverName, enabled, strength);
			if (changed && impl->Physics)
				impl->Physics->Rebuild(*impl->ScenePtr);
			return changed ? 1 : 0;
		}

		static int HostPhysicsImpulseApply(EntityId entity, int skeletonSlot, const char* boneName,
			const float impulse[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !impl->Physics || !impulse)
				return 0;
			int boneIndex = -1;
			if (boneName && *boneName)
			{
				RigBoneIndexFindByEntity(*impl->ScenePtr, Application::Get().AssetRegistryGet(),
					entity, skeletonSlot, boneName, boneIndex);
			}
			return impl->Physics->ImpulseApply(*impl->ScenePtr, entity, skeletonSlot, boneIndex,
				glm::vec3(impulse[0], impulse[1], impulse[2])) ? 1 : 0;
		}

		static int HostPhysicsContactCountGet()
		{
			Impl* impl = ImplGet(g_CurrentHost);
			return impl && impl->Physics ? static_cast<int>(impl->Physics->ContactsGet().size()) : 0;
		}

		static int HostPhysicsContactGet(int index, EntityId* outEntityA, int* outSkeletonSlotA, int* outBoneA,
			EntityId* outEntityB, int* outSkeletonSlotB, int* outBoneB,
			float outPoint[3], float outNormal[3], float* outImpulse, int* outSensor)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->Physics)
				return 0;
			const auto& contacts = impl->Physics->ContactsGet();
			if (index < 0 || index >= static_cast<int>(contacts.size()))
				return 0;
			const PhysicsContactEvent& event = contacts[static_cast<std::size_t>(index)];
			if (outEntityA) *outEntityA = event.EntityA;
			if (outEntityB) *outEntityB = event.EntityB;
			if (outSkeletonSlotA) *outSkeletonSlotA = event.SkeletonSlotA;
			if (outSkeletonSlotB) *outSkeletonSlotB = event.SkeletonSlotB;
			if (outBoneA) *outBoneA = event.BoneA;
			if (outBoneB) *outBoneB = event.BoneB;
			if (outPoint)
			{
				outPoint[0] = event.Point.x;
				outPoint[1] = event.Point.y;
				outPoint[2] = event.Point.z;
			}
			if (outNormal)
			{
				outNormal[0] = event.Normal.x;
				outNormal[1] = event.Normal.y;
				outNormal[2] = event.Normal.z;
			}
			if (outImpulse) *outImpulse = event.Impulse;
			if (outSensor) *outSensor = event.Sensor ? 1 : 0;
			return 1;
		}

		static int HostCharacterMove(EntityId entity, const float displacement[3], float deltaTime)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !impl->Physics || !displacement)
				return 0;
			return impl->Physics->CharacterMove(*impl->ScenePtr, entity,
				glm::vec3(displacement[0], displacement[1], displacement[2]), deltaTime) ? 1 : 0;
		}

		static int HostPhysicsRaycast(const float origin[3], const float direction[3], float maxDistance,
			EntityId ignoreEntity, float outPoint[3], float outNormal[3], float* outDistance,
			EntityId* outEntity, int* outSkeletonSlot, int* outBone)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->Physics || !origin || !direction)
				return 0;
			PhysicsWorld::RaycastHit hit;
			if (!impl->Physics->Raycast(
				glm::vec3(origin[0], origin[1], origin[2]),
				glm::vec3(direction[0], direction[1], direction[2]),
				maxDistance, hit, ignoreEntity))
			{
				return 0;
			}
			if (outPoint)
			{
				outPoint[0] = hit.Point.x;
				outPoint[1] = hit.Point.y;
				outPoint[2] = hit.Point.z;
			}
			if (outNormal)
			{
				outNormal[0] = hit.Normal.x;
				outNormal[1] = hit.Normal.y;
				outNormal[2] = hit.Normal.z;
			}
			if (outDistance) *outDistance = hit.Distance;
			if (outEntity) *outEntity = hit.Entity;
			if (outSkeletonSlot) *outSkeletonSlot = hit.SkeletonSlot;
			if (outBone) *outBone = hit.BoneIndex;
			return 1;
		}

		static int HostFootPlacementSolve(EntityId entity, int skeletonSlot, const char* footBone,
			const char* controlBone, float maxDistance, float groundOffset)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !impl->Physics || !footBone || !controlBone)
				return 0;
			return RigFootPlacementSolve(*impl->ScenePtr, Application::Get().AssetRegistryGet(),
				*impl->Physics, entity, skeletonSlot, footBone, controlBone, maxDistance, groundOffset) ? 1 : 0;
		}

		static int HostCharacterInputSet(EntityId entity, float moveX, float moveY, int jump)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			return CharacterInputSet(*impl->ScenePtr, entity, moveX, moveY, jump != 0) ? 1 : 0;
		}

		static int HostCharacterJump(EntityId entity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			return CharacterJumpRequest(*impl->ScenePtr, entity) ? 1 : 0;
		}

		static int HostCharacterTeleport(EntityId entity, float x, float y, float z)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !impl->Physics)
				return 0;
			return CharacterTeleport(*impl->ScenePtr, *impl->Physics, entity, glm::vec3(x, y, z)) ? 1 : 0;
		}

		static int HostCharacterEventConsume(EntityId entity, char* outEvent, int outSize)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			std::string eventName;
			if (!CharacterEventConsume(*impl->ScenePtr, entity, eventName))
				return 0;
			if (outEvent && outSize > 0)
			{
				std::snprintf(outEvent, static_cast<std::size_t>(outSize), "%s", eventName.c_str());
			}
			return 1;
		}

		static int HostCharacterMovementModeSet(EntityId entity, int mode)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			return CharacterMovementModeSet(*impl->ScenePtr, entity,
				static_cast<CharacterMovementMode>(glm::clamp(mode, 0, 4))) ? 1 : 0;
		}

		static int HostCharacterDropThrough(EntityId entity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			return impl && impl->ScenePtr && CharacterDropThroughRequest(*impl->ScenePtr, entity) ? 1 : 0;
		}

		static int HostCharacterExternalVelocityAdd(EntityId entity, const float delta[3])
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !delta)
				return 0;
			return CharacterExternalVelocityAdd(*impl->ScenePtr, entity,
				glm::vec3(delta[0], delta[1], delta[2])) ? 1 : 0;
		}

		static int HostCharacterCameraShake(EntityId entity, float amplitude, float duration)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			CharacterCameraShakeAdd(*impl->ScenePtr, entity, amplitude, duration);
			return 1;
		}

		static int HostPhysicsSphereCast(const float origin[3], float radius, const float direction[3],
			float maxDistance, EntityId ignoreEntity, float outPoint[3], float outNormal[3],
			float* outDistance, EntityId* outEntity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->Physics || !origin || !direction)
				return 0;
			PhysicsWorld::RaycastHit hit;
			if (!impl->Physics->SphereCast(glm::vec3(origin[0], origin[1], origin[2]), radius,
				glm::vec3(direction[0], direction[1], direction[2]), maxDistance, hit, ignoreEntity))
				return 0;
			if (outPoint) { outPoint[0] = hit.Point.x; outPoint[1] = hit.Point.y; outPoint[2] = hit.Point.z; }
			if (outNormal) { outNormal[0] = hit.Normal.x; outNormal[1] = hit.Normal.y; outNormal[2] = hit.Normal.z; }
			if (outDistance) *outDistance = hit.Distance;
			if (outEntity) *outEntity = hit.Entity;
			return 1;
		}

		static int HostPhysicsCapsuleCast(const float origin[3], float radius, float height,
			const float direction[3], float maxDistance, EntityId ignoreEntity, float outPoint[3],
			float outNormal[3], float* outDistance, EntityId* outEntity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->Physics || !origin || !direction)
				return 0;
			PhysicsWorld::RaycastHit hit;
			if (!impl->Physics->CapsuleCast(glm::vec3(origin[0], origin[1], origin[2]), radius, height,
				glm::vec3(direction[0], direction[1], direction[2]), maxDistance, hit, ignoreEntity))
				return 0;
			if (outPoint) { outPoint[0] = hit.Point.x; outPoint[1] = hit.Point.y; outPoint[2] = hit.Point.z; }
			if (outNormal) { outNormal[0] = hit.Normal.x; outNormal[1] = hit.Normal.y; outNormal[2] = hit.Normal.z; }
			if (outDistance) *outDistance = hit.Distance;
			if (outEntity) *outEntity = hit.Entity;
			return 1;
		}

		static int HostPhysicsOverlapSphere(const float origin[3], float radius, EntityId ignoreEntity,
			EntityId* outEntities, int maxEntities)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->Physics || !origin || !outEntities || maxEntities <= 0)
				return 0;
			std::vector<EntityId> entities;
			impl->Physics->OverlapSphere(glm::vec3(origin[0], origin[1], origin[2]), radius,
				entities, ignoreEntity);
			const int count = (std::min)(static_cast<int>(entities.size()), maxEntities);
			for (int i = 0; i < count; ++i)
				outEntities[i] = entities[static_cast<std::size_t>(i)];
			return count;
		}

		static int HostAnimationEventConsumeData(EntityId entity, char* outEvent, int eventSize,
			char* outPayload, int payloadSize)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			AnimationComponent* animation = AnimationGet(impl, entity);
			std::string eventName;
			std::string payload;
			if (!animation || !AnimationEventConsumeData(*animation, eventName, payload))
				return 0;
			if (outEvent && eventSize > 0)
				std::snprintf(outEvent, static_cast<std::size_t>(eventSize), "%s", eventName.c_str());
			if (outPayload && payloadSize > 0)
				std::snprintf(outPayload, static_cast<std::size_t>(payloadSize), "%s", payload.c_str());
			return 1;
		}

		static int HostCharacterHitReaction(EntityId entity, const float impulse[3], const char* solverName)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr || !impl->Physics || !impulse)
				return 0;
			return CharacterHitReactionApply(*impl->ScenePtr, *impl->Physics, entity,
				glm::vec3(impulse[0], impulse[1], impulse[2]), solverName ? solverName : "") ? 1 : 0;
		}

		static int HostCharacterGetUp(EntityId entity, const char* solverName)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			return CharacterGetUp(*impl->ScenePtr, entity, solverName ? solverName : "") ? 1 : 0;
		}

		static int HostCharacterFootIkCount(EntityId entity)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			return impl && impl->ScenePtr ? CharacterFootIkCount(*impl->ScenePtr, entity) : 0;
		}

		static int HostCharacterFootIkConfigGet(EntityId entity, int index, char* outName, int nameSize,
			char* outFootBone, int footBoneSize, char* outControlBone, int controlBoneSize,
			char* outChainRootBone, int chainRootBoneSize, float* outRaycastDistance,
			float* outGroundOffset, float* outWeight, int* outEnabled, int* outAlignToGround)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			const CharacterFootIkConfig* foot = CharacterFootIkConfigGet(*impl->ScenePtr, entity, index);
			if (!foot)
				return 0;
			CopyHostString(outName, nameSize, foot->Name);
			CopyHostString(outFootBone, footBoneSize, foot->FootBone);
			CopyHostString(outControlBone, controlBoneSize, foot->ControlBone);
			CopyHostString(outChainRootBone, chainRootBoneSize, foot->ChainRootBone);
			if (outRaycastDistance) *outRaycastDistance = foot->RaycastDistance;
			if (outGroundOffset) *outGroundOffset = foot->GroundOffset;
			if (outWeight) *outWeight = foot->Weight;
			if (outEnabled) *outEnabled = foot->Enabled ? 1 : 0;
			if (outAlignToGround) *outAlignToGround = foot->AlignToGround ? 1 : 0;
			return 1;
		}

		static int HostCharacterFootIkConfigSet(EntityId entity, int index, const char* name,
			const char* footBone, const char* controlBone, const char* chainRootBone,
			float raycastDistance, float groundOffset, float weight, int enabled, int alignToGround)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return -1;
			CharacterFootIkConfig config;
			const CharacterFootIkConfig* existing = CharacterFootIkConfigGet(*impl->ScenePtr, entity, index);
			config = existing ? *existing : CharacterFootIkConfig{};
			if (name) config.Name = name;
			if (footBone) config.FootBone = footBone;
			if (controlBone) config.ControlBone = controlBone;
			if (chainRootBone) config.ChainRootBone = chainRootBone;
			config.RaycastDistance = raycastDistance;
			config.GroundOffset = groundOffset;
			config.Weight = weight;
			config.Enabled = enabled != 0;
			config.AlignToGround = alignToGround != 0;
			return CharacterFootIkConfigSet(*impl->ScenePtr, entity, index, config);
		}

		static int HostCharacterFootIkStateGet(EntityId entity, int index, float outGroundPoint[3],
			float outGroundNormal[3], int* outGrounded, int* outApplied, float* outWeight)
		{
			Impl* impl = ImplGet(g_CurrentHost);
			if (!impl || !impl->ScenePtr)
				return 0;
			CharacterFootIkState state;
			if (!CharacterFootIkStateGet(*impl->ScenePtr, entity, index, state))
				return 0;
			if (outGroundPoint)
			{
				outGroundPoint[0] = state.GroundPoint.x;
				outGroundPoint[1] = state.GroundPoint.y;
				outGroundPoint[2] = state.GroundPoint.z;
			}
			if (outGroundNormal)
			{
				outGroundNormal[0] = state.GroundNormal.x;
				outGroundNormal[1] = state.GroundNormal.y;
				outGroundNormal[2] = state.GroundNormal.z;
			}
			if (outGrounded) *outGrounded = state.Grounded ? 1 : 0;
			if (outApplied) *outApplied = state.Applied ? 1 : 0;
			if (outWeight) *outWeight = state.Weight;
			return 1;
		}

		static int HostInputDeviceProfileSet(const char* profile)
		{
			return profile ? (InputSystemGet().DeviceProfileSet(profile) ? 1 : 0) : 0;
		}

		static int HostInputBindingConflictGet(const char* actionName, int bindingIndex)
		{
			return actionName ? InputSystemGet().BindingConflictActionGet(actionName, bindingIndex) : -1;
		}

		static int HostInputContextSet(const char* name, int enabled)
		{
			return name ? (InputSystemGet().ContextSetEnabled(name, enabled != 0) ? 1 : 0) : 0;
		}

		static int HostInputContextGet(const char* name)
		{
			return name && InputSystemGet().ContextEnabledGet(name) ? 1 : 0;
		}

		static int HostInputActionEnabledSet(const char* name, int enabled)
		{
			return name && InputSystemGet().ActionEnabledSet(name, enabled != 0) ? 1 : 0;
		}

		static int HostInputActionRebind(const char* name, int bindingIndex, int sourceType,
			int code, int component)
		{
			if (!name)
				return 0;
			const int clamped = glm::clamp(sourceType, 0,
				static_cast<int>(InputSourceType::MouseAxis));
			return InputSystemGet().ActionRebind(name, bindingIndex,
				static_cast<InputSourceType>(clamped), code, component) ? 1 : 0;
		}

		// ---- Module lifecycle ----------------------------------------------

		void HostFill()
		{
			Host = {};
			Host.Size = sizeof(RuneGameplayHost);
			Host.Log = &LogCallback;
			Host.TransformGet = &HostTransformGet;
			Host.TransformSet = &HostTransformSet;
			Host.EntityFind = &HostEntityFind;
			Host.TimeGet = &HostTimeGet;
			Host.InputActionGet = &HostInputActionGet;
			Host.InputActionPressed = &HostInputActionPressed;
			Host.InputConsumeTrigger = &HostInputConsumeTrigger;
			Host.AnimationParameterSet = &HostAnimationParameterSet;
			Host.AnimationStateSet = &HostAnimationStateSet;
			Host.AnimationTriggerFire = &HostAnimationTriggerFire;
			Host.AnimationEventConsume = &HostAnimationEventConsume;
			Host.ControlBoneSetLocal = &HostControlBoneSetLocal;
			Host.BoneWorldGet = &HostBoneWorldGet;
			Host.SocketGet = &HostSocketGet;
			Host.SocketAttach = &HostSocketAttach;
			Host.PhysicsSolverSet = &HostPhysicsSolverSet;
			Host.PhysicsImpulseApply = &HostPhysicsImpulseApply;
			Host.PhysicsContactCountGet = &HostPhysicsContactCountGet;
			Host.PhysicsContactGet = &HostPhysicsContactGet;
			Host.CharacterMove = &HostCharacterMove;
			Host.PhysicsRaycast = &HostPhysicsRaycast;
			Host.FootPlacementSolve = &HostFootPlacementSolve;
			Host.CharacterInputSet = &HostCharacterInputSet;
			Host.CharacterJump = &HostCharacterJump;
			Host.CharacterTeleport = &HostCharacterTeleport;
			Host.CharacterEventConsume = &HostCharacterEventConsume;
			Host.InputContextSet = &HostInputContextSet;
			Host.InputContextGet = &HostInputContextGet;
			Host.InputActionEnabledSet = &HostInputActionEnabledSet;
			Host.InputActionRebind = &HostInputActionRebind;
			Host.UserData = this;
			Host.CharacterMovementModeSet = &HostCharacterMovementModeSet;
			Host.CharacterDropThrough = &HostCharacterDropThrough;
			Host.CharacterExternalVelocityAdd = &HostCharacterExternalVelocityAdd;
			Host.CharacterCameraShake = &HostCharacterCameraShake;
			Host.PhysicsSphereCast = &HostPhysicsSphereCast;
			Host.PhysicsCapsuleCast = &HostPhysicsCapsuleCast;
			Host.PhysicsOverlapSphere = &HostPhysicsOverlapSphere;
			Host.AnimationEventConsumeData = &HostAnimationEventConsumeData;
			Host.InputDeviceProfileSet = &HostInputDeviceProfileSet;
			Host.InputBindingConflictGet = &HostInputBindingConflictGet;
			Host.CharacterHitReaction = &HostCharacterHitReaction;
			Host.CharacterGetUp = &HostCharacterGetUp;
			Host.CharacterFootIkCount = &HostCharacterFootIkCount;
			Host.CharacterFootIkConfigGet = &HostCharacterFootIkConfigGet;
			Host.CharacterFootIkConfigSet = &HostCharacterFootIkConfigSet;
			Host.CharacterFootIkStateGet = &HostCharacterFootIkStateGet;
			Host.AnimationEventEmit = &HostAnimationEventEmit;
			Host.AnimationEventConsumeRecord = &HostAnimationEventConsumeRecord;
			g_CurrentHost = &Host;
		}

		const RuneGameplayBehavior* FindBehavior(const std::string& name) const
		{
			if (!Current.Api || !Current.Api->BehaviorGet)
				return nullptr;
			const std::uint32_t count = Current.Api->BehaviorCount;
			for (std::uint32_t i = 0; i < count; ++i)
			{
				const RuneGameplayBehavior* behavior = Current.Api->BehaviorGet(i);
				if (behavior && behavior->Name && name == behavior->Name)
					return behavior;
			}
			return nullptr;
		}

		static void DestroyModule(LoadedModule& module)
		{
			if (module.Api && module.Api->Shutdown)
				module.Api->Shutdown();
			if (module.Handle)
			{
#if defined(_WIN32)
				FreeLibrary(static_cast<HMODULE>(module.Handle));
#else
				dlclose(module.Handle);
#endif
			}
			module.Handle = nullptr;
			module.Api = nullptr;
			if (!module.TempPath.empty())
			{
				std::error_code ec;
				std::filesystem::remove(module.TempPath, ec);
				module.TempPath.clear();
			}
		}

		void DestroyActive()
		{
			for (const ActiveBehavior& active : Active)
			{
				if (const RuneGameplayBehavior* behavior = FindBehavior(active.Name))
				{
					if (behavior->OnDestroy)
						behavior->OnDestroy(active.Entity, &Host);
				}
			}
			Active.clear();
		}

		bool CreateLoaded(const std::filesystem::path& source, LoadedModule& out, std::string& error)
		{
			std::error_code ec;
			if (source.empty() || !std::filesystem::is_regular_file(source, ec))
			{
				error = "Gameplay DLL not found: " + source.string();
				return false;
			}

			const std::filesystem::path tempDir = std::filesystem::temp_directory_path(ec);
			const std::filesystem::path baseDir = ec ? source.parent_path() : tempDir;
			const std::uint64_t processId =
#if defined(_WIN32)
				static_cast<std::uint64_t>(GetCurrentProcessId());
#else
				static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this));
#endif

			// A build tool may still be flushing the gameplay module when the timestamp
			// change is noticed; retry briefly so the copy sees the finished file.
			constexpr int maxAttempts = 30;
			for (int attempt = 0; attempt < maxAttempts; ++attempt)
			{
				++TempCounter;
				const std::string fileName = "rune_gameplay_" + std::to_string(TempCounter) + "_" +
					std::to_string(processId) + Platform::SharedLibraryExtensionGet();
				const std::filesystem::path tempPath = baseDir / fileName;

				ec.clear();
				std::filesystem::copy_file(source, tempPath, std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					error = "Failed to copy Gameplay DLL: " + ec.message();
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}

				void* handle = nullptr;
#if defined(_WIN32)
				handle = static_cast<void*>(LoadLibraryW(tempPath.wstring().c_str()));
				if (!handle)
				{
					error = "LoadLibrary failed for " + tempPath.string() + " (" + ModuleLoadErrorGet() + ")";
					std::filesystem::remove(tempPath, ec);
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}
				const RuneGameplayEntryFn entry = reinterpret_cast<RuneGameplayEntryFn>(
					reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), RUNE_GAMEPLAY_ENTRY_NAME)));
#else
				handle = dlopen(tempPath.c_str(), RTLD_NOW | RTLD_LOCAL);
				if (!handle)
				{
					error = "dlopen failed for " + tempPath.string() + " (" + ModuleLoadErrorGet() + ")";
					std::filesystem::remove(tempPath, ec);
					std::this_thread::sleep_for(std::chrono::milliseconds(15));
					continue;
				}
				const RuneGameplayEntryFn entry = reinterpret_cast<RuneGameplayEntryFn>(dlsym(handle, RUNE_GAMEPLAY_ENTRY_NAME));
#endif
				if (!entry)
				{
					error = "Gameplay DLL is missing entry point '" RUNE_GAMEPLAY_ENTRY_NAME "'";
#if defined(_WIN32)
					FreeLibrary(static_cast<HMODULE>(handle));
#else
					dlclose(handle);
#endif
					std::filesystem::remove(tempPath, ec);
					return false;
				}

				const RuneGameplayModule* api = entry(RUNE_GAMEPLAY_ABI_VERSION, &Host);
				if (!api || api->AbiVersion != RUNE_GAMEPLAY_ABI_VERSION)
				{
					error = "Gameplay DLL has an incompatible ABI version";
#if defined(_WIN32)
					FreeLibrary(static_cast<HMODULE>(handle));
#else
					dlclose(handle);
#endif
					std::filesystem::remove(tempPath, ec);
					return false;
				}

				out.Handle = handle;
				out.Api = api;
				out.TempPath = tempPath;
				return true;
			}
			return false;
		}

		void Reconcile()
		{
			if (!ScenePtr)
				return;
			Registry& registry = ScenePtr->RegistryGet();

			std::vector<ActiveBehavior> desired;
			registry.EachEntity([&](EntityId entity) {
				const ScriptComponent* scripts = registry.TryGet<ScriptComponent>(entity);
				if (!scripts)
					return;
				for (const std::string& name : scripts->Behaviors)
				{
					if (FindBehavior(name))
						desired.push_back(ActiveBehavior{ entity, name });
				}
			});
			const auto contains = [](const std::vector<ActiveBehavior>& list, EntityId entity, const std::string& name) {
				return std::any_of(list.begin(), list.end(), [&](const ActiveBehavior& entry) {
					return entry.Entity == entity && entry.Name == name;
				});
			};
			const auto indexOf = [](const std::vector<ActiveBehavior>& list, EntityId entity, const std::string& name) -> int {
				for (std::size_t i = 0; i < list.size(); ++i)
				{
					if (list[i].Entity == entity && list[i].Name == name)
						return static_cast<int>(i);
				}
				return -1;
			};

			Active.erase(std::remove_if(Active.begin(), Active.end(), [&](const ActiveBehavior& active) {
				if (contains(desired, active.Entity, active.Name))
					return false;
				if (const RuneGameplayBehavior* behavior = FindBehavior(active.Name))
				{
					if (behavior->OnDestroy)
						behavior->OnDestroy(active.Entity, &Host);
				}
				return true;
			}), Active.end());

			for (const ActiveBehavior& wanted : desired)
			{
				if (contains(Active, wanted.Entity, wanted.Name))
					continue;
				Active.push_back(wanted);
				if (const RuneGameplayBehavior* behavior = FindBehavior(wanted.Name))
				{
					if (behavior->OnStart)
						behavior->OnStart(wanted.Entity, &Host);
				}
			}
			(void)indexOf;
		}

		void StampRead()
		{
			std::error_code ec;
			Stamp = std::filesystem::last_write_time(DllPath, ec);
			if (ec)
				Stamp = {};
			Size = std::filesystem::file_size(DllPath, ec);
			if (ec)
				Size = 0;
			HasStamp = !ec;
		}

		bool LoadOrReload(bool initial)
		{
			if (DllPath.empty())
				return false;
			HasPending = false;
			StampRead();
			LoadedModule next;
			std::string error;
			if (!CreateLoaded(DllPath, next, error))
			{
				LastError = error;
				if (initial)
				{
					RUNE_WARN("Gameplay module not loaded: {}", error);
				}
				else
				{
					RUNE_ERROR("Gameplay hot reload failed: {}", error);
				}
				return false;
			}

			// Tear the previous module down after the new one validated, then swap.
			DestroyActive();
			DestroyModule(Current);
			Current = next;
			if (Current.Api->Initialize)
				Current.Api->Initialize(&Host);
			if (Playing)
				Reconcile();
			LastError.clear();

			std::vector<std::string> names;
			if (Current.Api && Current.Api->BehaviorGet)
			{
				for (std::uint32_t i = 0; i < Current.Api->BehaviorCount; ++i)
				{
					const RuneGameplayBehavior* behavior = Current.Api->BehaviorGet(i);
					if (behavior && behavior->Name)
						names.emplace_back(behavior->Name);
				}
			}
			std::string joined;
			for (const std::string& name : names)
			{
				if (!joined.empty())
					joined += ", ";
				joined += name;
			}
			RUNE_INFO("Gameplay module {}: {} ({} behavior(s): {})",
				initial ? "loaded" : "hot reloaded", DllPath.string(), names.size(), joined);
			return true;
		}
	};

	RuneGameplayHost* GameplayModule::Impl::g_CurrentHost = nullptr;

	GameplayModule::GameplayModule()
		: m_Impl(std::make_unique<Impl>())
	{
		m_Impl->HostFill();
	}

	GameplayModule::~GameplayModule()
	{
		Unload();
	}

	bool GameplayModule::Load(const std::filesystem::path& dllPath)
	{
		if (m_Impl->Current.Api)
			Unload();
		m_Impl->DllPath = dllPath;
		m_Impl->LastError.clear();
		return m_Impl->LoadOrReload(true);
	}

	void GameplayModule::Unload()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyActive();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
		Impl::DestroyModule(m_Impl->Current);
	}

	bool GameplayModule::IsLoaded() const
	{
		return m_Impl && m_Impl->Current.Api != nullptr;
	}

	const std::filesystem::path& GameplayModule::DllPathGet() const
	{
		return m_Impl->DllPath;
	}

	std::string GameplayModule::LastErrorGet() const
	{
		return m_Impl ? m_Impl->LastError : std::string();
	}

	bool GameplayModule::PollHotReload()
	{
		if (!m_Impl || m_Impl->DllPath.empty())
			return false;
		Impl& impl = *m_Impl;
		std::error_code ec;
		const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(impl.DllPath, ec);
		if (ec)
		{
			impl.HasPending = false;
			return false;
		}
		const std::uintmax_t size = std::filesystem::file_size(impl.DllPath, ec);
		if (ec)
		{
			impl.HasPending = false;
			return false;
		}
		if (impl.HasStamp && writeTime == impl.Stamp && size == impl.Size)
		{
			impl.HasPending = false;
			return false;
		}

		// Wait until the build tool stops touching the file so we never load a DLL
		// that is still being written (linkers update the file more than once).
		const auto now = std::chrono::steady_clock::now();
		if (!impl.HasPending || impl.PendingStamp != writeTime || impl.PendingSize != size)
		{
			impl.HasPending = true;
			impl.PendingStamp = writeTime;
			impl.PendingSize = size;
			impl.PendingSince = now;
			return false;
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - impl.PendingSince);
		if (elapsed.count() < 150)
			return false;
		impl.HasPending = false;
		return impl.LoadOrReload(!impl.Current.Api);
	}

	bool GameplayModule::HasBehavior(const std::string& name) const
	{
		return m_Impl && m_Impl->FindBehavior(name) != nullptr;
	}

	std::vector<std::string> GameplayModule::BehaviorNamesGet() const
	{
		std::vector<std::string> names;
		if (!m_Impl || !m_Impl->Current.Api || !m_Impl->Current.Api->BehaviorGet)
			return names;
		const std::uint32_t count = m_Impl->Current.Api->BehaviorCount;
		for (std::uint32_t i = 0; i < count; ++i)
		{
			if (const RuneGameplayBehavior* behavior = m_Impl->Current.Api->BehaviorGet(i))
			{
				if (behavior->Name)
					names.emplace_back(behavior->Name);
			}
		}
		return names;
	}

	void GameplayModule::BeginPlay(Scene& scene)
	{
		if (!m_Impl)
			return;
		EndPlay();
		m_Impl->ScenePtr = &scene;
		m_Impl->Playing = true;
		m_Impl->Time = 0.0;
		m_Impl->Reconcile();
	}

	void GameplayModule::EndPlay()
	{
		if (!m_Impl)
			return;
		m_Impl->DestroyActive();
		m_Impl->Playing = false;
		m_Impl->ScenePtr = nullptr;
	}

	void GameplayModule::Update(float deltaTime)
	{
		if (!m_Impl)
			return;
		PollHotReload();
		if (!m_Impl->Playing)
			return;
		m_Impl->Time += deltaTime;
		if (m_Impl->Current.Api && m_Impl->Current.Api->Update)
			m_Impl->Current.Api->Update(deltaTime);
		m_Impl->Reconcile();
		if (!m_Impl->ScenePtr)
			return;
		// Copy because callbacks may attach/detach behaviors indirectly.
		const std::vector<Impl::ActiveBehavior> active = m_Impl->Active;
		for (const Impl::ActiveBehavior& entry : active)
		{
			if (const RuneGameplayBehavior* behavior = m_Impl->FindBehavior(entry.Name))
			{
				if (behavior->OnUpdate)
					behavior->OnUpdate(entry.Entity, deltaTime, &m_Impl->Host);
			}
		}
	}

	bool GameplayModule::IsPlaying() const
	{
		return m_Impl && m_Impl->Playing;
	}

	void GameplayModule::SetPhysicsWorld(PhysicsWorld* physics)
	{
		if (m_Impl)
			m_Impl->Physics = physics;
	}

	std::filesystem::path GameplayModule::DefaultDllPathGet(const std::filesystem::path& projectDirectory)
	{
		if (!projectDirectory.empty())
			return ProjectGameplayLibraryPathGet(projectDirectory);
		return Platform::ExecutableDirectoryGet() / Platform::SharedLibraryFileNameGet("Gameplay");
	}
}
