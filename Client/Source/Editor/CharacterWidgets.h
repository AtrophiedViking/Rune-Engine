#pragma once
#include "imgui.h"
#include "ECS/Components.h"
#include "Character/CharacterRuntime.h"
#include "Input/InputSystem.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <string>
#include <vector>

// Shared character-controller widgets used by the Rig Editor and Inspector:
// state pills, metric cards, property tables, capsule/input diagrams and a
// rolling speed/vertical-velocity telemetry graph.
namespace CharacterUi
{
	struct TelemetrySample
	{
		float Time = 0.0f;
		float Speed = 0.0f;
		float VerticalSpeed = 0.0f;
		float InputMagnitude = 0.0f;
		float InputX = 0.0f;
		float InputY = 0.0f;
		float GroundFriction = 0.5f;
		bool Grounded = false;
		bool Jumping = false;
		bool Crouching = false;
		bool Sliding = false;
		bool CrouchBlocked = false;
		bool Enabled = true;
		std::uint8_t MovementMode = 0;
		std::string Surface = "Default";
	};

	struct TelemetryEventMarker
	{
		float Time = 0.0f;
		std::string Name;
	};

	struct TelemetryBuffer
	{
		static constexpr float SampleInterval = 0.033f;
		static constexpr float WindowSeconds = 6.0f;
		static constexpr std::size_t MaxSamples = 240;

		std::deque<TelemetrySample> Samples;
		std::vector<TelemetryEventMarker> Events;
		float Elapsed = 0.0f;
		float Accumulator = 0.0f;

		void Clear()
		{
			Samples.clear();
			Events.clear();
			Elapsed = 0.0f;
			Accumulator = 0.0f;
		}

		void MarkEvent(const std::string& name)
		{
			Events.push_back({ Elapsed, name });
			while (Events.size() > 64)
				Events.erase(Events.begin());
		}

		bool SaveCsv(const std::string& path) const
		{
			if (path.empty())
				return false;
			std::ofstream out(path, std::ios::binary);
			if (!out)
				return false;
			out << "time,speed,vertical_speed,input_magnitude,input_x,input_y,grounded,jumping,"
				"crouching,sliding,crouch_blocked,movement_mode,ground_friction,surface\n";
			for (const TelemetrySample& sample : Samples)
			{
				out << sample.Time << ',' << sample.Speed << ',' << sample.VerticalSpeed << ','
					<< sample.InputMagnitude << ',' << sample.InputX << ',' << sample.InputY << ','
					<< (sample.Grounded ? 1 : 0) << ',' << (sample.Jumping ? 1 : 0) << ','
					<< (sample.Crouching ? 1 : 0) << ',' << (sample.Sliding ? 1 : 0) << ','
					<< (sample.CrouchBlocked ? 1 : 0) << ','
					<< static_cast<int>(sample.MovementMode) << ',' << sample.GroundFriction << ','
					<< sample.Surface << '\n';
			}
			for (const TelemetryEventMarker& event : Events)
				out << "# event " << event.Time << ' ' << event.Name << '\n';
			return out.good();
		}

		void Sample(const Rune::CharacterControllerComponent& character, float inputX, float inputY,
			float deltaTime, bool force = false)
		{
			const float dt = (std::max)(deltaTime, 0.0f);
			Elapsed += dt;
			Accumulator += dt;
			if (!force && !Samples.empty() && Accumulator < SampleInterval)
				return;
			Accumulator = 0.0f;
			TelemetrySample sample;
			sample.Time = Elapsed;
			sample.Speed = std::sqrt(character.Velocity.x * character.Velocity.x +
				character.Velocity.z * character.Velocity.z);
			sample.VerticalSpeed = character.Velocity.y;
			sample.InputX = inputX;
			sample.InputY = inputY;
			sample.InputMagnitude = (std::min)(1.0f, std::sqrt(inputX * inputX + inputY * inputY));
			sample.Grounded = character.Grounded;
			sample.Jumping = character.Jumping;
			sample.Crouching = character.Crouching;
			sample.Sliding = character.Sliding;
			sample.CrouchBlocked = character.CrouchBlocked;
			sample.GroundFriction = character.GroundFriction;
			sample.MovementMode = static_cast<std::uint8_t>(character.MovementMode);
			sample.Surface = character.GroundSurface;
			sample.Enabled = character.Enabled;
			Samples.push_back(sample);
			while (Samples.size() > MaxSamples)
				Samples.pop_front();
			while (Samples.size() > 2 && Samples.back().Time - Samples.front().Time > WindowSeconds + 1.0f)
				Samples.pop_front();
		}
	};

	inline ImVec4 AccentColor() { return ImVec4(0.36f, 0.68f, 0.98f, 1.0f); }
	inline ImVec4 GoodColor() { return ImVec4(0.38f, 0.82f, 0.52f, 1.0f); }
	inline ImVec4 WarnColor() { return ImVec4(0.98f, 0.73f, 0.30f, 1.0f); }
	inline ImVec4 BadColor() { return ImVec4(0.94f, 0.42f, 0.42f, 1.0f); }
	inline ImVec4 MutedColor() { return ImVec4(0.58f, 0.63f, 0.72f, 1.0f); }
	inline ImVec4 SeriesSpeedColor() { return ImVec4(0.36f, 0.68f, 0.98f, 1.0f); }
	inline ImVec4 SeriesInputColor() { return ImVec4(0.98f, 0.73f, 0.30f, 1.0f); }
	inline ImVec4 SeriesVerticalColor() { return ImVec4(0.38f, 0.86f, 0.62f, 1.0f); }

	inline ImU32 ColorU32(const ImVec4& color, float alpha = 1.0f)
	{
		return ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, color.w * alpha));
	}

	inline ImVec4 MixColor(const ImVec4& a, const ImVec4& b, float t)
	{
		return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
			a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
	}

	inline void DrawArrow(ImDrawList* draw, const ImVec2& from, const ImVec2& to, ImU32 color, float thickness = 1.6f)
	{
		const ImVec2 delta(to.x - from.x, to.y - from.y);
		const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
		if (length < 0.5f)
			return;
		const ImVec2 unit(delta.x / length, delta.y / length);
		const ImVec2 perp(-unit.y, unit.x);
		draw->AddLine(from, to, color, thickness);
		const float head = (std::min)(9.0f, length * 0.45f);
		const ImVec2 back(to.x - unit.x * head, to.y - unit.y * head);
		draw->AddTriangleFilled(to,
			ImVec2(back.x + perp.x * head * 0.5f, back.y + perp.y * head * 0.5f),
			ImVec2(back.x - perp.x * head * 0.5f, back.y - perp.y * head * 0.5f), color);
	}

	inline void DrawDashedLine(ImDrawList* draw, const ImVec2& a, const ImVec2& b, ImU32 color,
		float dash = 4.0f, float gap = 3.0f, float thickness = 1.0f)
	{
		const ImVec2 delta(b.x - a.x, b.y - a.y);
		const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
		if (length < dash)
		{
			draw->AddLine(a, b, color, thickness);
			return;
		}
		const ImVec2 unit(delta.x / length, delta.y / length);
		for (float t = 0.0f; t < length; t += dash + gap)
		{
			const float end = (std::min)(t + dash, length);
			draw->AddLine(ImVec2(a.x + unit.x * t, a.y + unit.y * t),
				ImVec2(a.x + unit.x * end, a.y + unit.y * end), color, thickness);
		}
	}

	inline const char* FacingModeName(Rune::CharacterFacingMode mode)
	{
		switch (mode)
		{
		case Rune::CharacterFacingMode::None: return "None";
		case Rune::CharacterFacingMode::Movement: return "Face Movement";
		case Rune::CharacterFacingMode::Camera: return "Face Camera";
		}
		return "None";
	}

	inline float HorizontalSpeedGet(const Rune::CharacterControllerComponent& character)
	{
		return std::sqrt(character.Velocity.x * character.Velocity.x +
			character.Velocity.z * character.Velocity.z);
	}

	inline const char* MovementModeName(Rune::CharacterMovementMode mode)
	{
		switch (mode)
		{
		case Rune::CharacterMovementMode::Grounded: return "Grounded";
		case Rune::CharacterMovementMode::Ladder: return "Ladder";
		case Rune::CharacterMovementMode::Swim: return "Swim";
		case Rune::CharacterMovementMode::Fly: return "Fly";
		case Rune::CharacterMovementMode::Slide: return "Slide";
		}
		return "Grounded";
	}

	inline const char* MotionStateGet(const Rune::CharacterControllerComponent& character)
	{
		if (!character.Enabled)
			return "Disabled";
		if (character.MovementMode == Rune::CharacterMovementMode::Ladder)
			return "Climbing";
		if (character.MovementMode == Rune::CharacterMovementMode::Swim)
			return "Swimming";
		if (character.MovementMode == Rune::CharacterMovementMode::Fly)
			return "Flying";
		if (character.MovementMode == Rune::CharacterMovementMode::Slide || character.Sliding)
			return "Sliding";
		if (!character.Grounded)
			return character.Jumping ? "Jumping" : "Airborne";
		if (character.WallHit)
			return "Wall";
		if (character.Crouching)
			return "Crouching";
		const float speed = HorizontalSpeedGet(character);
		if (speed < 0.2f)
			return "Idle";
		if (speed >= character.SprintSpeed * 0.85f)
			return "Sprint";
		if (speed >= character.RunSpeed * 0.85f)
			return "Run";
		return "Walk";
	}

	inline ImVec4 MotionStateColorGet(const Rune::CharacterControllerComponent& character)
	{
		if (!character.Enabled)
			return MutedColor();
		if (!character.Grounded)
			return WarnColor();
		if (character.WallHit)
			return BadColor();
		if (character.Crouching)
			return WarnColor();
		const float speed = HorizontalSpeedGet(character);
		return speed < 0.2f ? MutedColor() : AccentColor();
	}

	inline void InputSampleGet(const Rune::CharacterControllerComponent& character, float& inputX, float& inputY)
	{
		if (character.UseInput)
			Rune::InputSystemGet().Value2DGet(character.ActionMove, inputX, inputY);
		else
		{
			inputX = character.ExternalInputX;
			inputY = character.ExternalInputY;
		}
	}

	struct PillItem
	{
		const char* Label = "";
		bool Active = true;
		ImVec4 Color = ImVec4(0.36f, 0.68f, 0.98f, 1.0f);
		const char* Tooltip = nullptr;
	};

	inline void PillRow(const char* id, const std::vector<PillItem>& items)
	{
		if (items.empty())
			return;
		ImGui::PushID(id);
		const float textHeight = ImGui::GetTextLineHeight();
		const float padX = 8.0f;
		const float padY = 4.0f;
		const float gap = 5.0f;
		const float available = ImGui::GetContentRegionAvail().x;
		const ImVec2 startScreen = ImGui::GetCursorScreenPos();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		float x = 0.0f;
		float y = 0.0f;
		float rowHeight = textHeight + padY * 2.0f;
		for (int index = 0; index < static_cast<int>(items.size()); ++index)
		{
			const PillItem& item = items[static_cast<std::size_t>(index)];
			const ImVec2 textSize = ImGui::CalcTextSize(item.Label);
			const ImVec2 size(textSize.x + padX * 2.0f, textHeight + padY * 2.0f);
			if (x > 0.0f && x + size.x > available + 0.5f)
			{
				x = 0.0f;
				y += size.y + gap;
			}
			rowHeight = (std::max)(rowHeight, size.y);
			const ImVec2 pos(startScreen.x + x, startScreen.y + y);
			ImGui::SetCursorScreenPos(pos);
			ImGui::PushID(index);
			ImGui::InvisibleButton("pill", size);
			const bool hovered = ImGui::IsItemHovered();
			ImGui::PopID();
			const ImVec4 base = item.Color;
			const float alpha = item.Active ? (hovered ? 0.38f : 0.28f) : (hovered ? 0.18f : 0.10f);
			draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y),
				ColorU32(base, alpha), size.y * 0.5f);
			draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y),
				ColorU32(base, item.Active ? 0.95f : 0.42f), size.y * 0.5f, 0, 1.0f);
			const ImVec4 textColor = item.Active
				? MixColor(base, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.42f)
				: MixColor(MutedColor(), base, 0.35f);
			draw->AddText(ImVec2(pos.x + padX, pos.y + padY), ColorU32(textColor), item.Label);
			if (hovered && item.Tooltip && item.Tooltip[0])
				ImGui::SetTooltip("%s", item.Tooltip);
			x += size.x + gap;
		}
		const float totalHeight = y + rowHeight;
		ImGui::SetCursorScreenPos(startScreen);
		ImGui::Dummy(ImVec2((std::max)(1.0f, available), totalHeight));
		ImGui::PopID();
	}

	inline void MetricCard(const char* label, const char* value, const char* sublabel,
		const ImVec4& accent, float height = 54.0f)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		const ImVec2 size(width, height);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);
		draw->AddRectFilled(ImVec2(pos.x + 4.0f, pos.y + 6.0f), ImVec2(pos.x + 7.0f, pos.y + size.y - 6.0f),
			ColorU32(accent, 0.95f), 1.5f);
		draw->AddText(ImVec2(pos.x + 14.0f, pos.y + 5.0f), ColorU32(MutedColor(), 0.95f), label);
		draw->AddText(ImVec2(pos.x + 14.0f, pos.y + 20.0f), ImGui::GetColorU32(ImGuiCol_Text), value);
		if (sublabel && sublabel[0])
		{
			const ImVec2 subSize = ImGui::CalcTextSize(sublabel);
			const float subX = pos.x + size.x - subSize.x - 8.0f;
			if (subX > pos.x + 14.0f + ImGui::CalcTextSize(value).x + 6.0f)
			{
				draw->AddText(ImVec2(subX, pos.y + size.y - subSize.y - 5.0f),
					ColorU32(MutedColor(), 0.9f), sublabel);
			}
		}
		ImGui::Dummy(size);
	}

	inline bool BeginProperties(const char* id, float labelWidth = 122.0f)
	{
		if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX))
			return false;
		ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
		ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
		return true;
	}

	inline void PropLabel(const char* label, const char* tooltip = nullptr)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(label);
		if (tooltip && tooltip[0] && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
	}

	inline bool PropFloat(const char* label, float* value, float speed, float minValue, float maxValue,
		const char* format = "%.2f", const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		const bool changed = ImGui::DragFloat("##value", value, speed, minValue, maxValue, format);
		ImGui::PopID();
		return changed;
	}

	inline bool PropSliderFloat(const char* label, float* value, float minValue, float maxValue,
		const char* format = "%.2f", const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		const bool changed = ImGui::SliderFloat("##value", value, minValue, maxValue, format,
			ImGuiSliderFlags_AlwaysClamp);
		ImGui::PopID();
		return changed;
	}

	inline bool PropInt(const char* label, int* value, float speed, int minValue, int maxValue,
		const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		const bool changed = ImGui::DragInt("##value", value, speed, minValue, maxValue);
		ImGui::PopID();
		return changed;
	}

	inline bool PropUInt(const char* label, ImU32* value, const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		char buffer[32]{};
		std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(*value));
		bool changed = false;
		if (ImGui::InputText("##value", buffer, sizeof(buffer),
			ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase))
		{
			char* end = nullptr;
			const unsigned long parsed = std::strtoul(buffer, &end, 16);
			if (end && end != buffer)
			{
				*value = static_cast<ImU32>(parsed);
				changed = true;
			}
		}
		ImGui::PopID();
		return changed;
	}

	inline void PropValue(const char* label, const char* value)
	{
		ImGui::PushID(label);
		PropLabel(label);
		ImGui::TableSetColumnIndex(1);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(value);
		ImGui::PopID();
	}

	inline bool PropCheckbox(const char* label, bool* value, const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		const bool changed = ImGui::Checkbox("##value", value);
		ImGui::PopID();
		return changed;
	}

	inline bool PropText(const char* label, std::string& value, const char* tooltip = nullptr)
	{
		ImGui::PushID(label);
		PropLabel(label, tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		char buffer[128]{};
		std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
		const bool changed = ImGui::InputText("##value", buffer, sizeof(buffer)) != 0;
		if (changed)
			value = buffer;
		ImGui::PopID();
		return changed;
	}

	struct MetricCardData
	{
		const char* Label = "";
		const char* Value = "";
		const char* SubLabel = "";
		ImVec4 Accent = ImVec4(0.36f, 0.68f, 0.98f, 1.0f);
	};

	inline void MetricRow(const char* id, const MetricCardData* cards, int count, float height = 54.0f)
	{
		if (count <= 0)
			return;
		ImGui::PushID(id);
		if (ImGui::BeginTable("##metricRow", count, ImGuiTableFlags_SizingStretchSame |
			ImGuiTableFlags_NoPadOuterX))
		{
			for (int index = 0; index < count; ++index)
			{
				ImGui::TableNextColumn();
				MetricCard(cards[index].Label, cards[index].Value, cards[index].SubLabel,
					cards[index].Accent, height);
			}
			ImGui::EndTable();
		}
		ImGui::PopID();
	}

	// Draws a two-part capsule side view plus a top-down facing/camera compass.
	inline void CapsuleDiagram(const Rune::CharacterControllerComponent& character,
		float facingYawDegrees, float cameraYawDegrees, float height = 178.0f)
	{
		ImGui::PushID("capsuleDiagram");
		const ImVec2 size(ImGui::GetContentRegionAvail().x, height);
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##canvas", size);
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);

		const float compassRadius = 27.0f;
		const ImVec2 compassCenter(pos.x + size.x - compassRadius - 12.0f, pos.y + 48.0f);
		const float floorY = pos.y + size.y - 22.0f;
		const float capsuleLeft = pos.x + 12.0f;
		const float capsuleRight = compassCenter.x - compassRadius - 12.0f;
		const float capsuleWidth = (std::max)(30.0f, capsuleRight - capsuleLeft);
		const float centerX = capsuleLeft + capsuleWidth * 0.5f;
		const float usableHeight = (std::max)(40.0f, floorY - (pos.y + 26.0f));
		const float extents = (std::max)(character.Height + (std::max)(0.0f, character.CenterOffset), 0.8f) + 0.15f;
		const float scale = usableHeight / extents;
		const float radiusPixels = (std::max)(4.0f, (std::min)(character.Radius * scale, capsuleWidth * 0.42f));
		const float bottom = floorY - character.CenterOffset * scale;
		const float top = floorY - (character.CenterOffset + character.Height) * scale;
		const float capRadius = (std::min)(radiusPixels, (std::max)(1.0f, (bottom - top) * 0.5f));
		const ImVec4 outline = character.Enabled ? AccentColor() : MutedColor();
		const ImVec4 fill = character.Grounded ? AccentColor() : WarnColor();
		const ImU32 fillColor = ColorU32(fill, 0.17f);
		const ImU32 outlineColor = ColorU32(outline, 0.95f);

		// Ground line.
		draw->AddLine(ImVec2(capsuleLeft, floorY), ImVec2(capsuleRight, floorY),
			ColorU32(MutedColor(), 0.55f), 1.0f);
		// Capsule.
		draw->AddRectFilled(ImVec2(centerX - radiusPixels, top + capRadius),
			ImVec2(centerX + radiusPixels, bottom - capRadius), fillColor);
		draw->AddCircleFilled(ImVec2(centerX, top + capRadius), radiusPixels, fillColor);
		draw->AddCircleFilled(ImVec2(centerX, bottom - capRadius), radiusPixels, fillColor);
		draw->AddRect(ImVec2(centerX - radiusPixels, top + capRadius),
			ImVec2(centerX + radiusPixels, bottom - capRadius), outlineColor, 0.0f, 0, 1.5f);
		draw->AddCircle(ImVec2(centerX, top + capRadius), radiusPixels, outlineColor, 24, 1.5f);
		draw->AddCircle(ImVec2(centerX, bottom - capRadius), radiusPixels, outlineColor, 24, 1.5f);
		// Center line.
		const float centerY = (top + bottom) * 0.5f;
		DrawDashedLine(draw, ImVec2(centerX, top + 4.0f), ImVec2(centerX, bottom - 4.0f),
			ColorU32(MutedColor(), 0.35f), 3.0f, 4.0f, 1.0f);

		// Crouch preview.
		const float crouchTop = floorY - (character.CenterOffset + character.CrouchHeight) * scale;
		if (character.Crouching)
		{
			draw->AddRect(ImVec2(centerX - radiusPixels - 3.0f, crouchTop),
				ImVec2(centerX + radiusPixels + 3.0f, bottom), ColorU32(WarnColor(), 0.9f), 3.0f, 0, 1.5f);
			draw->AddText(ImVec2(centerX + radiusPixels + 8.0f, crouchTop - 6.0f),
				ColorU32(WarnColor(), 0.95f), "Crouch");
		}
		else
		{
			DrawDashedLine(draw, ImVec2(capsuleLeft, crouchTop), ImVec2(capsuleRight, crouchTop),
				ColorU32(MutedColor(), 0.28f), 3.0f, 4.0f, 1.0f);
		}

		// Height / radius labels.
		char label[64]{};
		std::snprintf(label, sizeof(label), "%.2fm", character.Height);
		draw->AddText(ImVec2(capsuleLeft, top - 15.0f), ColorU32(MutedColor(), 0.95f), label);
		std::snprintf(label, sizeof(label), "r %.2fm", character.Radius);
		draw->AddText(ImVec2(capsuleLeft, floorY + 4.0f), ColorU32(MutedColor(), 0.8f), label);

		// Vertical velocity arrow.
		const float vy = character.Velocity.y;
		if (std::abs(vy) > 0.05f)
		{
			const float arrowLength = (std::min)(48.0f, std::abs(vy) * 5.0f);
			const ImVec2 from(centerX + radiusPixels + 12.0f, centerY);
			const ImVec2 to(from.x, from.y - (vy >= 0.0f ? arrowLength : -arrowLength));
			DrawArrow(draw, from, to, ColorU32(vy >= 0.0f ? GoodColor() : BadColor(), 0.95f), 1.8f);
			std::snprintf(label, sizeof(label), "%+.1f", vy);
			draw->AddText(ImVec2(from.x + 4.0f, (from.y + to.y) * 0.5f - 7.0f),
				ColorU32(vy >= 0.0f ? GoodColor() : BadColor(), 0.95f), label);
		}

		// Top-down compass.
		draw->AddCircleFilled(compassCenter, compassRadius, ColorU32(panel, 0.85f), 32);
		draw->AddCircle(compassCenter, compassRadius, ColorU32(border, 0.95f), 32, 1.0f);
		draw->AddLine(ImVec2(compassCenter.x, compassCenter.y - compassRadius + 3.0f),
			ImVec2(compassCenter.x, compassCenter.y + compassRadius - 3.0f), ColorU32(MutedColor(), 0.35f), 1.0f);
		draw->AddLine(ImVec2(compassCenter.x - compassRadius + 3.0f, compassCenter.y),
			ImVec2(compassCenter.x + compassRadius - 3.0f, compassCenter.y), ColorU32(MutedColor(), 0.35f), 1.0f);
		const auto topDownVector = [&](float yawRadians) {
			// Yaw 0 faces -Z; screen +Y is world +Z.
			return ImVec2(-std::sin(yawRadians), -std::cos(yawRadians));
		};
		const auto drawCompassArrow = [&](float yawRadians, float length, const ImVec4& color) {
			const ImVec2 dir = topDownVector(yawRadians);
			const ImVec2 to(compassCenter.x + dir.x * length, compassCenter.y + dir.y * length);
			DrawArrow(draw, compassCenter, to, ColorU32(color, 0.95f), 1.8f);
		};
		drawCompassArrow(glm::radians(cameraYawDegrees), compassRadius * 0.68f, AccentColor());
		drawCompassArrow(glm::radians(facingYawDegrees), compassRadius * 0.80f, GoodColor());
		const float velocitySpeed = HorizontalSpeedGet(character);
		if (velocitySpeed > 0.15f)
		{
			const float yaw = std::atan2(-character.Velocity.x, -character.Velocity.z);
			drawCompassArrow(yaw, compassRadius * 0.55f, WarnColor());
		}
		draw->AddText(ImVec2(compassCenter.x - compassRadius + 5.0f, compassCenter.y + compassRadius + 5.0f),
			ColorU32(MutedColor(), 0.85f), "F / C");

		// Side velocity readout.
		std::snprintf(label, sizeof(label), "%.2f m/s", velocitySpeed);
		draw->AddText(ImVec2(capsuleLeft, pos.y + 6.0f), ImGui::GetColorU32(ImGuiCol_Text), label);

		if (hovered)
		{
			ImGui::SetTooltip(
				"Capsule: radius %.2fm, height %.2fm, offset %.2fm\n"
				"Grounded + facing / camera compass\n"
				"Green: facing, Blue: camera yaw, Amber: velocity",
				character.Radius, character.Height, character.CenterOffset);
		}
		ImGui::PopID();
	}

	inline void SpeedLadder(const Rune::CharacterControllerComponent& character, float currentSpeed, float height = 98.0f)
	{
		ImGui::PushID("speedLadder");
		const ImVec2 size(ImGui::GetContentRegionAvail().x, height);
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##canvas", size);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);
		const float maxSpeed = (std::max)(1.0f, (std::max)(character.SprintSpeed, character.RunSpeed));
		const char* labels[4] = { "Walk", "Run", "Sprint", "Crouch" };
		const float speeds[4] = { character.WalkSpeed, character.RunSpeed, character.SprintSpeed, character.CrouchSpeed };
		const ImVec4 colors[4] = { GoodColor(), AccentColor(), WarnColor(), MixColor(AccentColor(), MutedColor(), 0.5f) };
		const float left = pos.x + 58.0f;
		const float right = pos.x + size.x - 44.0f;
		const float barHeight = 12.0f;
		const float rowStep = (size.y - 16.0f) / 4.0f;
		for (int index = 0; index < 4; ++index)
		{
			const float y = pos.y + 10.0f + rowStep * index;
			draw->AddText(ImVec2(pos.x + 10.0f, y - 1.0f), ColorU32(MutedColor(), 0.95f), labels[index]);
			const float width = (right - left) * (std::max)(0.0f, (std::min)(1.0f, speeds[index] / maxSpeed));
			draw->AddRectFilled(ImVec2(left, y), ImVec2(right, y + barHeight), ColorU32(panel, 1.0f), 2.0f);
			draw->AddRectFilled(ImVec2(left, y), ImVec2(left + width, y + barHeight),
				ColorU32(colors[index], currentSpeed > 0.1f && currentSpeed >= speeds[index] * 0.92f ? 0.9f : 0.55f), 2.0f);
			char buffer[48]{};
			std::snprintf(buffer, sizeof(buffer), "%.1f", speeds[index]);
			draw->AddText(ImVec2(right + 6.0f, y - 1.0f), ColorU32(MutedColor(), 0.9f), buffer);
		}
		// Current speed marker.
		const float markerX = left + (right - left) * (std::max)(0.0f, (std::min)(1.0f, currentSpeed / maxSpeed));
		draw->AddLine(ImVec2(markerX, pos.y + 5.0f), ImVec2(markerX, pos.y + size.y - 5.0f),
			ColorU32(ImGui::GetStyleColorVec4(ImGuiCol_Text), 0.85f), 1.5f);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Configured speeds and current horizontal speed (%.2f m/s).", currentSpeed);
		ImGui::PopID();
	}

	inline void InputPad(float inputX, float inputY, bool enabled, float sizePx = 124.0f)
	{
		ImGui::PushID("inputPad");
		const ImVec2 size(ImGui::GetContentRegionAvail().x, sizePx);
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##canvas", size);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);
		const float radius = (std::min)(size.x, size.y) * 0.5f - 16.0f;
		const ImVec2 center(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);
		draw->AddCircleFilled(center, radius, ColorU32(panel, 1.0f), 40);
		draw->AddCircle(center, radius, ColorU32(border, 0.95f), 40, 1.0f);
		draw->AddCircle(center, radius * 0.25f, ColorU32(MutedColor(), 0.45f), 24, 1.0f);
		draw->AddLine(ImVec2(center.x - radius, center.y), ImVec2(center.x + radius, center.y),
			ColorU32(MutedColor(), 0.35f), 1.0f);
		draw->AddLine(ImVec2(center.x, center.y - radius), ImVec2(center.x, center.y + radius),
			ColorU32(MutedColor(), 0.35f), 1.0f);
		const float cx = (std::max)(-1.0f, (std::min)(1.0f, inputX));
		const float cy = (std::max)(-1.0f, (std::min)(1.0f, inputY));
		const ImVec2 dot(center.x + cx * radius * 0.82f, center.y - cy * radius * 0.82f);
		const ImVec4 dotColor = enabled ? AccentColor() : MutedColor();
		draw->AddCircleFilled(dot, 6.0f, ColorU32(dotColor, 0.95f), 20);
		draw->AddCircle(dot, 8.0f, ColorU32(dotColor, 0.45f), 20, 1.0f);
		DrawArrow(draw, center, dot, ColorU32(dotColor, 0.65f), 1.4f);
		draw->AddText(ImVec2(center.x - radius, pos.y + 6.0f), ColorU32(MutedColor(), 0.8f), "+Y");
		draw->AddText(ImVec2(pos.x + 7.0f, center.y - 7.0f), ColorU32(MutedColor(), 0.8f), "-X");
		draw->AddText(ImVec2(pos.x + size.x - 27.0f, center.y - 7.0f), ColorU32(MutedColor(), 0.8f), "+X");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Move input (X %.2f, Y %.2f). %s", inputX, inputY,
				enabled ? "Driven by Input Actions." : "Driven by scripts / external input.");
		ImGui::PopID();
	}

	inline float NiceRangeCeil(float value, float minimum)
	{
		value = (std::max)(value, minimum);
		if (value <= 0.0001f)
			return minimum;
		const float exponent = std::floor(std::log10(value));
		const float magnitude = std::pow(10.0f, exponent);
		const float normalized = value / magnitude;
		const float nice = normalized <= 1.0f ? 1.0f
			: normalized <= 2.0f ? 2.0f
			: normalized <= 2.5f ? 2.5f
			: normalized <= 4.0f ? 4.0f
			: normalized <= 5.0f ? 5.0f
			: normalized <= 8.0f ? 8.0f
			: 10.0f;
		return nice * magnitude;
	}

	inline void TelemetryGraph(const TelemetryBuffer& buffer, float height = 170.0f)
	{
		ImGui::PushID("telemetryGraph");
		const ImVec2 size(ImGui::GetContentRegionAvail().x, height);
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##canvas", size);
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);

		const std::size_t count = buffer.Samples.size();
		if (count < 2)
		{
			draw->AddText(ImVec2(pos.x + 12.0f, pos.y + 12.0f), ColorU32(MutedColor(), 0.9f),
				"Telemetry: enable Preview Character or Play");
			ImGui::PopID();
			return;
		}
		const auto& samples = buffer.Samples;
		const float tEnd = samples.back().Time;
		const float tStart = (std::max)(samples.front().Time, tEnd - TelemetryBuffer::WindowSeconds);
		const float tSpan = (std::max)(0.5f, tEnd - tStart);
		float maxSpeed = 2.0f;
		float maxVertical = 1.0f;
		for (const TelemetrySample& sample : samples)
		{
			maxSpeed = (std::max)(maxSpeed, (std::max)(sample.Speed, sample.InputMagnitude * 2.0f));
			maxVertical = (std::max)(maxVertical, std::abs(sample.VerticalSpeed));
		}
		maxSpeed = NiceRangeCeil(maxSpeed * 1.12f, 2.0f);
		maxVertical = NiceRangeCeil(maxVertical * 1.15f, 2.0f);

		const float padLeft = 34.0f;
		const float padRight = 8.0f;
		const float padTop = 24.0f;
		const float padBottom = 17.0f;
		const float gap = 16.0f;
		const float plotWidth = (std::max)(16.0f, size.x - padLeft - padRight);
		const float totalPlotHeight = (std::max)(24.0f, size.y - padTop - padBottom - gap);
		const float speedHeight = totalPlotHeight * 0.58f;
		const float verticalHeight = totalPlotHeight - speedHeight;
		const ImVec2 speedMin(pos.x + padLeft, pos.y + padTop);
		const ImVec2 speedMax(speedMin.x + plotWidth, speedMin.y + speedHeight);
		const ImVec2 verticalMin(speedMin.x, speedMax.y + gap);
		const ImVec2 verticalMax(verticalMin.x + plotWidth, verticalMin.y + verticalHeight);

		// Header legend.
		const float headerY = pos.y + 7.0f;
		draw->AddText(ImVec2(pos.x + 10.0f, headerY), ColorU32(ImGui::GetStyleColorVec4(ImGuiCol_Text), 0.9f), "Telemetry");
		float legendX = pos.x + 86.0f;
		const auto legendItem = [&](const char* label, const ImVec4& color) {
			draw->AddRectFilled(ImVec2(legendX, headerY + 4.0f), ImVec2(legendX + 7.0f, headerY + 11.0f),
				ColorU32(color, 0.95f), 1.5f);
			draw->AddText(ImVec2(legendX + 11.0f, headerY), ColorU32(MutedColor(), 0.95f), label);
			legendX += 11.0f + ImGui::CalcTextSize(label).x + 10.0f;
		};
		legendItem("Speed", SeriesSpeedColor());
		legendItem("Input", SeriesInputColor());
		legendItem("Vertical", SeriesVerticalColor());

		const ImU32 gridColor = ColorU32(MutedColor(), 0.20f);
		const ImU32 axisColor = ColorU32(MutedColor(), 0.55f);
		const auto mapX = [&](float time) {
			return speedMin.x + (time - tStart) / tSpan * plotWidth;
		};
		// Speed grid.
		for (int step = 0; step <= 4; ++step)
		{
			const float t = static_cast<float>(step) / 4.0f;
			const float y = speedMax.y - t * speedHeight;
			draw->AddLine(ImVec2(speedMin.x, y), ImVec2(speedMax.x, y), step == 0 ? axisColor : gridColor, 1.0f);
			char label[32]{};
			std::snprintf(label, sizeof(label), "%.1f", maxSpeed * t);
			draw->AddText(ImVec2(pos.x + 6.0f, y - 7.0f), ColorU32(MutedColor(), 0.85f), label);
		}
		// Vertical grid (symmetric around zero).
		for (int step = -2; step <= 2; ++step)
		{
			const float t = static_cast<float>(step) / 2.0f;
			const float y = verticalMin.y + verticalHeight * (0.5f - 0.5f * t);
			draw->AddLine(ImVec2(verticalMin.x, y), ImVec2(verticalMax.x, y), step == 0 ? axisColor : gridColor, 1.0f);
			char label[32]{};
			std::snprintf(label, sizeof(label), "%+.1f", maxVertical * t);
			draw->AddText(ImVec2(pos.x + 6.0f, y - 7.0f), ColorU32(MutedColor(), 0.85f), label);
		}
		// Time grid.
		for (int step = 1; step < 6; ++step)
		{
			const float x = speedMin.x + plotWidth * (static_cast<float>(step) / 6.0f);
			draw->AddLine(ImVec2(x, speedMin.y), ImVec2(x, speedMax.y), gridColor, 1.0f);
			draw->AddLine(ImVec2(x, verticalMin.y), ImVec2(x, verticalMax.y), gridColor, 1.0f);
		}
		draw->AddText(ImVec2(speedMin.x, verticalMax.y + 2.0f), ColorU32(MutedColor(), 0.8f), "-6s");
		const char* nowText = "now";
		draw->AddText(ImVec2(speedMax.x - ImGui::CalcTextSize(nowText).x, verticalMax.y + 2.0f),
			ColorU32(MutedColor(), 0.8f), nowText);

		const auto speedY = [&](float value) {
			return speedMax.y - std::clamp(value / maxSpeed, 0.0f, 1.0f) * speedHeight;
		};
		const auto verticalY = [&](float value) {
			const float normalized = std::clamp(value / maxVertical, -1.0f, 1.0f);
			return verticalMin.y + verticalHeight * (0.5f - 0.5f * normalized);
		};
		// Grounded ribbon under the speed plot.
		for (std::size_t i = 1; i < samples.size(); ++i)
		{
			if (samples[i].Time < tStart)
				continue;
			const float x0 = mapX(samples[i - 1].Time);
			const float x1 = mapX(samples[i].Time);
			draw->AddLine(ImVec2(x0, speedMax.y + 3.0f), ImVec2(x1, speedMax.y + 3.0f),
				ColorU32(samples[i].Grounded ? GoodColor() : WarnColor(), 0.75f), 2.0f);
		}
		// Event markers (jump/land/slide/surface/state transitions).
		for (const TelemetryEventMarker& marker : buffer.Events)
		{
			if (marker.Time < tStart || marker.Time > tEnd)
				continue;
			const float x = mapX(marker.Time);
			draw->AddLine(ImVec2(x, speedMin.y), ImVec2(x, verticalMax.y),
				ColorU32(WarnColor(), 0.38f), 1.0f);
			char eventLabel[28]{};
			std::snprintf(eventLabel, sizeof(eventLabel), "%.12s", marker.Name.c_str());
			draw->AddText(ImVec2(x + 2.0f, verticalMax.y - 13.0f),
				ColorU32(WarnColor(), 0.9f), eventLabel);
		}
		// Series.
		for (std::size_t i = 1; i < samples.size(); ++i)
		{
			if (samples[i].Time < tStart && samples[i - 1].Time < tStart)
				continue;
			const float x0 = mapX(samples[i - 1].Time);
			const float x1 = mapX(samples[i].Time);
			draw->AddLine(ImVec2(x0, speedY(samples[i - 1].Speed)),
				ImVec2(x1, speedY(samples[i].Speed)), ColorU32(SeriesSpeedColor(), 0.95f), 1.8f);
			draw->AddLine(ImVec2(x0, speedY(samples[i - 1].InputMagnitude * 2.0f)),
				ImVec2(x1, speedY(samples[i].InputMagnitude * 2.0f)), ColorU32(SeriesInputColor(), 0.8f), 1.3f);
			draw->AddLine(ImVec2(x0, verticalY(samples[i - 1].VerticalSpeed)),
				ImVec2(x1, verticalY(samples[i].VerticalSpeed)), ColorU32(SeriesVerticalColor(), 0.95f), 1.8f);
		}
		// Current value dots + readouts.
		const TelemetrySample& last = samples.back();
		const ImVec2 speedDot(speedMax.x, speedY(last.Speed));
		const ImVec2 verticalDot(verticalMax.x, verticalY(last.VerticalSpeed));
		draw->AddCircleFilled(speedDot, 3.5f, ColorU32(SeriesSpeedColor(), 1.0f));
		draw->AddCircleFilled(verticalDot, 3.5f, ColorU32(SeriesVerticalColor(), 1.0f));
		char readout[64]{};
		std::snprintf(readout, sizeof(readout), "%.2f m/s", last.Speed);
		draw->AddText(ImVec2(speedMax.x - ImGui::CalcTextSize(readout).x - 4.0f, speedMin.y + 3.0f),
			ColorU32(SeriesSpeedColor(), 0.95f), readout);

		if (hovered)
		{
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			const float hoverT = std::clamp((mouse.x - speedMin.x) / plotWidth, 0.0f, 1.0f);
			const float targetTime = tStart + hoverT * tSpan;
			const TelemetrySample* nearest = &samples.front();
			for (const TelemetrySample& sample : samples)
			{
				if (std::abs(sample.Time - targetTime) < std::abs(nearest->Time - targetTime))
					nearest = &sample;
			}
			const float x = mapX(nearest->Time);
			draw->AddLine(ImVec2(x, speedMin.y), ImVec2(x, verticalMax.y), ColorU32(MutedColor(), 0.7f), 1.0f);
			draw->AddCircleFilled(ImVec2(x, speedY(nearest->Speed)), 3.0f, ColorU32(SeriesSpeedColor(), 1.0f));
			draw->AddCircleFilled(ImVec2(x, verticalY(nearest->VerticalSpeed)), 3.0f, ColorU32(SeriesVerticalColor(), 1.0f));
			ImGui::SetTooltip(
				"t = %.2fs%s\nSpeed %.2f m/s\nVertical %+.2f m/s\nInput %.2f (%.2f, %.2f)\n%s",
				nearest->Time,
				nearest->Grounded ? "  |  Grounded" : "  |  Airborne",
				nearest->Speed, nearest->VerticalSpeed,
				nearest->InputMagnitude, nearest->InputX, nearest->InputY,
				nearest->Jumping ? "Jumping" : nearest->Crouching ? "Crouching" : "");
		}
		ImGui::PopID();
	}

	inline void PitchRangeWidget(const Rune::FollowCameraComponent& follow, float height = 34.0f)
	{
		ImGui::PushID("pitchRange");
		const ImVec2 size(ImGui::GetContentRegionAvail().x, height);
		const ImVec2 pos = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##canvas", size);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
		const ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
		draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(panel, 0.72f), 5.0f);
		draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ColorU32(border, 0.9f), 5.0f);
		const float left = pos.x + 10.0f;
		const float right = pos.x + size.x - 10.0f;
		const float barY = pos.y + 13.0f;
		const float barHeight = 8.0f;
		const auto toX = [&](float pitch) {
			const float t = (std::clamp(pitch, -90.0f, 90.0f) + 90.0f) / 180.0f;
			return left + (right - left) * t;
		};
		draw->AddRectFilled(ImVec2(left, barY), ImVec2(right, barY + barHeight), ColorU32(panel, 1.0f), 3.0f);
		draw->AddRectFilled(ImVec2(toX(follow.MinPitch), barY), ImVec2(toX(follow.MaxPitch), barY + barHeight),
			ColorU32(AccentColor(), 0.75f), 3.0f);
		draw->AddLine(ImVec2(toX(0.0f), barY - 2.0f), ImVec2(toX(0.0f), barY + barHeight + 2.0f),
			ColorU32(MutedColor(), 0.5f), 1.0f);
		const float currentX = toX(follow.Pitch);
		draw->AddCircleFilled(ImVec2(currentX, barY + barHeight * 0.5f), 5.0f,
			ColorU32(GoodColor(), 0.95f), 16);
		const float minX = toX(follow.MinPitch);
		const float maxX = toX(follow.MaxPitch);
		draw->AddLine(ImVec2(minX, barY - 3.0f), ImVec2(minX, barY + barHeight + 3.0f),
			ColorU32(AccentColor(), 0.95f), 1.5f);
		draw->AddLine(ImVec2(maxX, barY - 3.0f), ImVec2(maxX, barY + barHeight + 3.0f),
			ColorU32(AccentColor(), 0.95f), 1.5f);
		char label[48]{};
		std::snprintf(label, sizeof(label), "Pitch %.0f°", follow.Pitch);
		draw->AddText(ImVec2(left, pos.y + 24.0f), ColorU32(MutedColor(), 0.9f), label);
		std::snprintf(label, sizeof(label), "%.0f° .. %.0f°", follow.MinPitch, follow.MaxPitch);
		draw->AddText(ImVec2(right - ImGui::CalcTextSize(label).x, pos.y + 24.0f), ColorU32(MutedColor(), 0.85f), label);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Allowed camera pitch range (blue) and current pitch (green).");
		ImGui::PopID();
	}
}
