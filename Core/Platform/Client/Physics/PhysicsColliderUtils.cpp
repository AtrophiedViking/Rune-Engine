#include "PhysicsColliderUtils.h"
#include "Animation/AnimationSampler.h"
#include "Assets/AssetRegistry.h"
#include "ECS/Resource/Scene.h"
#include "ECS/TransformUtils.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace Rune
{
	namespace
	{
		struct SkeletonBinding
		{
			const SkeletonAsset* Skeleton = nullptr;
			const ModelAsset* Model = nullptr;
			const AnimationComponent* Animation = nullptr;
		};

		void ResolveSkeletonBinding(
			const Scene& scene,
			const AssetRegistry& assets,
			EntityId entity,
			int skeletonSlot,
			const ModelAsset& model,
			SkeletonBinding& out)
		{
			std::size_t slot = static_cast<std::size_t>((std::max)(0, skeletonSlot));
			if (slot >= model.skeletonIds.size())
				slot = 0;
			if (slot >= model.skeletonIds.size())
				return;

			const AssetId skeletonId = model.skeletonIds[slot];
			out.Skeleton = assets.SkeletonTryGet(skeletonId);
			if (!out.Skeleton)
				return;

			out.Model = &model;
			const Registry& registry = scene.RegistryGet();
			out.Animation = registry.TryGet<AnimationComponent>(entity);
		}
	}

	glm::mat4 PhysicsColliderLocalTransformGet(const ColliderData& collider)
	{
		return glm::translate(glm::mat4(1.0f), collider.LocalPosition)
			* TransformRotationMatrixGet(collider.LocalRotation);
	}

	const std::vector<glm::mat4>& ColliderPoseCache::JointWorldMatricesGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot)
	{
		const Key key{ entity, skeletonSlot };
		if (const auto it = m_JointWorlds.find(key); it != m_JointWorlds.end())
			return it->second;

		std::vector<glm::mat4>& worlds = m_JointWorlds[key];
		const Registry& registry = scene.RegistryGet();
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model)
			return worlds;

		SkeletonBinding binding{};
		ResolveSkeletonBinding(scene, assets, entity, skeletonSlot, *model, binding);
		if (!binding.Skeleton)
			return worlds;

		EvaluateSkeletonJointWorldMatrices(
			*binding.Skeleton, binding.Animation, binding.Model, assets, worlds, m_ApplyPhysicsOverrides);
		return worlds;
	}

	bool BoneAttachmentGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot,
		int boneIndex,
		BoneAttachment& out)
	{
		out = BoneAttachment{};
		const Registry& registry = scene.RegistryGet();
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model || skeletonSlot < 0 ||
			skeletonSlot >= static_cast<int>(model->skeletonIds.size()))
			return false;

		const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(skeletonSlot)];
		const SkeletonAsset* skeleton = assets.SkeletonTryGet(skeletonId);
		if (!skeleton || boneIndex < 0 ||
			boneIndex >= static_cast<int>(skeleton->joints.size()))
			return false;

		out.Skeleton = skeleton;
		out.SkeletonSlot = skeletonSlot;
		out.JointIndex = boneIndex;
		out.EntityWorld = EntityWorldTransformGet(scene, entity);
		for (const ModelMesh& modelMesh : model->meshes)
		{
			if (modelMesh.Skeleton == skeletonId)
			{
				out.MeshLocal = modelMesh.LocalTransform;
				break;
			}
		}
		return true;
	}

	glm::mat4 PhysicsBoneWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		int skeletonSlot,
		int boneIndex,
		ColliderPoseCache* poseCache)
	{
		BoneAttachment attachment{};
		if (!BoneAttachmentGet(scene, assets, entity, skeletonSlot, boneIndex, attachment))
			return glm::mat4(1.0f);

		const glm::mat4 modelToWorld = attachment.EntityWorld * attachment.MeshLocal;
		if (poseCache)
		{
			const std::vector<glm::mat4>& jointWorlds =
				poseCache->JointWorldMatricesGet(scene, assets, entity, skeletonSlot);
			if (attachment.JointIndex >= 0 && attachment.JointIndex < static_cast<int>(jointWorlds.size()))
				return modelToWorld * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)];
			return modelToWorld;
		}

		const Registry& registry = scene.RegistryGet();
		const auto* mesh = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = mesh ? assets.ModelTryGet(mesh->Model) : nullptr;
		if (!model)
			return modelToWorld;

		SkeletonBinding binding{};
		ResolveSkeletonBinding(scene, assets, entity, skeletonSlot, *model, binding);
		if (!binding.Skeleton)
			return modelToWorld;

		std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(
			*binding.Skeleton, binding.Animation, binding.Model, assets, jointWorlds);
		if (attachment.JointIndex < 0 || attachment.JointIndex >= static_cast<int>(jointWorlds.size()))
			return modelToWorld;
		return modelToWorld * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)];
	}

	glm::mat4 PhysicsBodyWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		const PhysicsBodyRef& bodyRef,
		ColliderPoseCache* poseCache)
	{
		if (!bodyRef.IsValid())
			return glm::mat4(1.0f);
		if (bodyRef.IsBone())
		{
			return PhysicsBoneWorldTransformGet(scene, assets, bodyRef.Entity,
				bodyRef.SkeletonSlot, bodyRef.BoneIndex, poseCache);
		}
		return EntityWorldTransformGet(scene, bodyRef.Entity);
	}

	glm::mat4 PhysicsColliderWorldTransformGet(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		std::size_t colliderIndex,
		ColliderPoseCache* poseCache)
	{
		const Registry& registry = scene.RegistryGet();
		const auto* body = registry.TryGet<RigidBodyComponent>(entity);
		if (!body || colliderIndex >= body->Colliders.size())
			return glm::mat4(1.0f);

		const ColliderData& collider = body->Colliders[colliderIndex];
		const glm::mat4 entityWorld = EntityWorldTransformGet(scene, entity);
		const glm::mat4 colliderLocal = PhysicsColliderLocalTransformGet(collider);
		if (collider.Target != ColliderTarget::Bone)
			return entityWorld * colliderLocal;

		BoneAttachment attachment{};
		if (!BoneAttachmentGet(scene, assets, entity, collider.SkeletonSlot, collider.BoneIndex, attachment))
			return entityWorld * colliderLocal;

		const glm::mat4 modelToWorld = attachment.EntityWorld * attachment.MeshLocal;
		if (poseCache)
		{
			const std::vector<glm::mat4>& jointWorlds =
				poseCache->JointWorldMatricesGet(scene, assets, entity, collider.SkeletonSlot);
			if (attachment.JointIndex >= 0 && attachment.JointIndex < static_cast<int>(jointWorlds.size()))
				return modelToWorld * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)] * colliderLocal;
			return modelToWorld * colliderLocal;
		}

		const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
		if (!model)
			return modelToWorld * colliderLocal;

		SkeletonBinding binding{};
		ResolveSkeletonBinding(scene, assets, entity, collider.SkeletonSlot, *model, binding);
		if (!binding.Skeleton)
			return modelToWorld * colliderLocal;

		std::vector<glm::mat4> jointWorlds;
		EvaluateSkeletonJointWorldMatrices(
			*binding.Skeleton, binding.Animation, binding.Model, assets, jointWorlds);
		if (attachment.JointIndex < 0 || attachment.JointIndex >= static_cast<int>(jointWorlds.size()))
			return modelToWorld * colliderLocal;

		return modelToWorld * jointWorlds[static_cast<std::size_t>(attachment.JointIndex)] * colliderLocal;
	}

	bool PhysicsColliderHullFit(
		const Scene& scene,
		const AssetRegistry& assets,
		EntityId entity,
		ColliderData& collider)
	{
		const Registry& registry = scene.RegistryGet();
		const auto* meshComponent = registry.TryGet<MeshComponent>(entity);
		const ModelAsset* model = meshComponent ? assets.ModelTryGet(meshComponent->Model) : nullptr;
		if (!model)
			return false;

		const SkeletonAsset* skeleton = nullptr;
		if (collider.Target == ColliderTarget::Bone)
		{
			if (collider.SkeletonSlot < 0 ||
				collider.SkeletonSlot >= static_cast<int>(model->skeletonIds.size()))
			{
				return false;
			}
			const AssetId skeletonId = model->skeletonIds[static_cast<std::size_t>(collider.SkeletonSlot)];
			skeleton = assets.SkeletonTryGet(skeletonId);
			if (!skeleton || collider.BoneIndex < 0 ||
				collider.BoneIndex >= static_cast<int>(skeleton->joints.size()))
			{
				return false;
			}
		}

		// Use the exact inverse-bind matrix the skinning shader applies so a
		// fitted hull and the deformed mesh share the same bone-local frame.
		const glm::mat4 boneBindInverse = skeleton
			? skeleton->joints[static_cast<std::size_t>(collider.BoneIndex)].inverseBind
			: glm::mat4(1.0f);

		std::vector<glm::vec3> points;
		for (const ModelMesh& modelMesh : model->meshes)
		{
			const MeshAsset* meshAsset = assets.MeshTryGet(modelMesh.Mesh);
			if (!meshAsset || meshAsset->collisionVertices.empty())
				continue;
			if (collider.Target == ColliderTarget::Bone &&
				(modelMesh.Skeleton == INVALID_ASSET_ID || modelMesh.Skeleton != model->skeletonIds[static_cast<std::size_t>(collider.SkeletonSlot)]))
			{
				continue;
			}

			for (const CollisionVertex& vertex : meshAsset->collisionVertices)
			{
				if (collider.Target == ColliderTarget::Bone)
				{
					// Assign each vertex to its dominant bone. This keeps per-bone
					// hulls compact and avoids pulling vertices from neighbouring limbs.
					int bestJoint = -1;
					float bestWeight = 0.0f;
					for (int slot = 0; slot < 4; ++slot)
					{
						if (vertex.weights[slot] > bestWeight)
						{
							bestWeight = vertex.weights[slot];
							bestJoint = static_cast<int>(vertex.joints[slot]);
						}
					}
					if (bestJoint != collider.BoneIndex || bestWeight <= 0.001f)
						continue;
				}

				const glm::vec3 modelPosition = glm::vec3(
					modelMesh.LocalTransform * glm::vec4(vertex.position, 1.0f));
				const glm::vec3 localPosition = collider.Target == ColliderTarget::Bone
					? glm::vec3(boneBindInverse * glm::vec4(modelPosition, 1.0f))
					: modelPosition;
				if (std::isfinite(localPosition.x) && std::isfinite(localPosition.y) && std::isfinite(localPosition.z))
					points.push_back(localPosition);
			}
		}

		auto hullPoints = [&]() -> std::vector<glm::vec3> {
			constexpr std::size_t kMaxHullPoints = 200;
			if (points.size() < 4)
				return {};

			// Coarse spatial deduplication: retain the point farthest from the
			// centroid in each occupied grid cell, then farthest-point sample down
			// to Jolt's convex hull vertex budget.
			glm::vec3 boundsMin(std::numeric_limits<float>::max());
			glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
			for (const glm::vec3& point : points)
			{
				boundsMin = glm::min(boundsMin, point);
				boundsMax = glm::max(boundsMax, point);
			}
			const glm::vec3 extent = boundsMax - boundsMin;
			const float maxExtent = (std::max)({ extent.x, extent.y, extent.z, 0.0001f });
			const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
			constexpr int kGrid = 16;
			const float cellSize = maxExtent / static_cast<float>(kGrid);
			const float inverseCell = cellSize > 0.000001f ? 1.0f / cellSize : 0.0f;

			std::unordered_map<std::uint64_t, std::pair<float, glm::vec3>> cells;
			for (const glm::vec3& point : points)
			{
				const int x = glm::clamp(static_cast<int>((point.x - boundsMin.x) * inverseCell), 0, kGrid - 1);
				const int y = glm::clamp(static_cast<int>((point.y - boundsMin.y) * inverseCell), 0, kGrid - 1);
				const int z = glm::clamp(static_cast<int>((point.z - boundsMin.z) * inverseCell), 0, kGrid - 1);
				const std::uint64_t key = (static_cast<std::uint64_t>(x) << 16) |
					(static_cast<std::uint64_t>(y) << 8) | static_cast<std::uint64_t>(z);
				const float distance = glm::dot(point - center, point - center);
				auto [it, inserted] = cells.emplace(key, std::pair<float, glm::vec3>{ distance, point });
				if (!inserted && distance > it->second.first)
					it->second = { distance, point };
			}

			std::vector<glm::vec3> reduced;
			reduced.reserve(cells.size());
			for (const auto& entry : cells)
				reduced.push_back(entry.second.second);
			if (reduced.size() <= kMaxHullPoints)
				return reduced;

			std::vector<float> minDistance(reduced.size(), std::numeric_limits<float>::max());
			std::vector<std::uint8_t> selected(reduced.size(), 0);
			std::vector<glm::vec3> chosen;
			chosen.reserve(kMaxHullPoints);
			std::size_t current = 0;
			float farthest = -1.0f;
			for (std::size_t index = 0; index < reduced.size(); ++index)
			{
				const float distance = glm::dot(reduced[index] - center, reduced[index] - center);
				if (distance > farthest)
				{
					farthest = distance;
					current = index;
				}
			}
			for (std::size_t step = 0; step < kMaxHullPoints; ++step)
			{
				selected[current] = 1;
				chosen.push_back(reduced[current]);
				std::size_t next = reduced.size();
				float bestDistance = -1.0f;
				for (std::size_t index = 0; index < reduced.size(); ++index)
				{
					if (selected[index])
						continue;
					const float distance = glm::dot(reduced[index] - reduced[current], reduced[index] - reduced[current]);
					if (distance < minDistance[index])
						minDistance[index] = distance;
					if (minDistance[index] > bestDistance)
					{
						bestDistance = minDistance[index];
						next = index;
					}
				}
				if (next == reduced.size())
					break;
				current = next;
			}
			return chosen;
		}();

		if (hullPoints.size() < 4)
			return false;

		glm::vec3 boundsMin = hullPoints.front();
		glm::vec3 boundsMax = hullPoints.front();
		for (const glm::vec3& point : hullPoints)
		{
			boundsMin = glm::min(boundsMin, point);
			boundsMax = glm::max(boundsMax, point);
		}
		collider.Shape = ColliderType::ConvexHull;
		collider.HullPoints = std::move(hullPoints);
		collider.LocalPosition = glm::vec3(0.0f);
		collider.LocalRotation = glm::vec3(0.0f);
		collider.ShapeSize = glm::max(boundsMax - boundsMin, glm::vec3(0.01f));
		return true;
	}
}
