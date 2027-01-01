#include "ClientLayer.h"
#include "Application-Client.h"
#include "Physics/PhysicsWorld.h"
#include "ECS/Components.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>

void ClientLayer::RenderPhysicsPanel()
{
	if (!m_ShowPhysicsPanel)
		return;

	if (ImGui::Begin("Physics", &m_ShowPhysicsPanel, ImGuiWindowFlags_NoFocusOnAppearing))
	{
		auto& registry = m_Scene.RegistryGet();
		ImGui::Text("Jolt Bodies: %zu", m_PhysicsWorld ? m_PhysicsWorld->BodyCountGet() : 0);
		ImGui::TextDisabled("%s",
			m_IsPlaying ? (m_PhysicsPaused ? "Play mode · Paused" : "Play mode · Running")
			: "Edit mode · Physics runs in Play mode");

		if (!m_IsPlaying)
		{
			if (ImGui::Button("Play"))
				PlayScene();
		}
		else
		{
			if (ImGui::Button("Stop"))
				StopScene();
			ImGui::SameLine();
			if (ImGui::Checkbox("Pause", &m_PhysicsPaused) && m_PhysicsPaused && m_PhysicsWorld)
				m_PhysicsWorld->AccumulatorReset();
			ImGui::SameLine();
			ImGui::BeginDisabled(!m_PhysicsPaused);
			if (ImGui::Button("Step Frame"))
			{
				if (m_PhysicsWorld)
				{
					m_PhysicsWorld->AccumulatorReset();
					m_PhysicsWorld->Step(m_Scene, m_PhysicsWorld->FixedTimestepGet());
				}
			}
			ImGui::EndDisabled();
		}
		ImGui::SameLine();
		if (ImGui::Button("Rebuild"))
		{
			m_PhysicsRebuildPending = false;
			if (m_PhysicsWorld)
				m_PhysicsWorld->Rebuild(m_Scene);
		}

		ImGui::Checkbox("Physics Debug Visualization", &m_PhysicsDebugSettings.Enabled);
		ImGui::TextDisabled("  Visual options: Renderer > Physics Debug");

		if (m_PhysicsWorld)
		{
			ImGui::SeparatorText("World");
			glm::vec3 gravity = m_PhysicsWorld->GravityGet();
			if (ImGui::DragFloat3("Gravity", &gravity.x, 0.05f, -100.0f, 100.0f))
				m_PhysicsWorld->GravitySet(gravity);
			ImGui::SameLine();
			if (ImGui::Button("Default##GravityDefault"))
				m_PhysicsWorld->GravitySet({ 0.0f, -9.81f, 0.0f });

			float fixedTimestep = m_PhysicsWorld->FixedTimestepGet();
			if (ImGui::DragFloat("Fixed Timestep", &fixedTimestep, 0.001f, 1.0f / 240.0f, 0.1f, "%.4f s"))
				m_PhysicsWorld->FixedTimestepSet(fixedTimestep);
			ImGui::TextDisabled("  %.1f Hz", 1.0f / (std::max)(m_PhysicsWorld->FixedTimestepGet(), 0.0001f));

			int maxSubSteps = m_PhysicsWorld->MaxSubStepsGet();
			if (ImGui::DragInt("Max Sub Steps", &maxSubSteps, 0.1f, 1, 16))
				m_PhysicsWorld->MaxSubStepsSet(maxSubSteps);
		}
		else
		{
			ImGui::TextDisabled("Jolt Physics world is not initialized");
		}

		ImGui::SeparatorText("Scene Rigid Bodies");
		int bodyCount = 0;
		registry.EachEntity([&](Rune::EntityId entity) {
			auto* body = registry.TryGet<Rune::RigidBodyComponent>(entity);
			if (!body)
				return;
			++bodyCount;
			const auto* name = registry.TryGet<Rune::NameComponent>(entity);
			const char* motionNames[] = { "Static", "Kinematic", "Dynamic" };
			int enabledSolvers = 0;
			for (const Rune::PhysicsSolver& solver : body->Solvers)
				enabledSolvers += solver.Enabled ? 1 : 0;
			const std::string solverText = body->Solvers.empty()
				? std::string()
				: " · " + std::to_string(enabledSolvers) + "/" + std::to_string(body->Solvers.size()) + " solvers";
			char label[400];
			std::snprintf(label, sizeof(label), "%s  [%s%s · %zu colliders · %zu constraints]%s##physBody%llu",
				name ? name->Name.c_str() : "Entity",
				motionNames[static_cast<int>(body->Motion)],
				solverText.c_str(),
				body->Colliders.size(),
				body->Constraints.size(),
				body->Enabled ? "" : " (disabled)",
				static_cast<unsigned long long>(entity));
			if (ImGui::Selectable(label, entity == m_SelectedEntity))
				SelectEntity(entity);
		});
		if (bodyCount == 0)
			ImGui::TextDisabled("No rigid bodies in the scene");
	}
	ImGui::End();
}

