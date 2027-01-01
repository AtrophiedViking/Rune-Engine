#include "InputSystem.h"
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <string>

namespace Rune
{
	namespace
	{
		bool InRange(int value, int limit)
		{
			return value >= 0 && value < limit;
		}
	}

	InputSystem& InputSystemGet()
	{
		return InputSystem::Get();
	}

	InputSystem& InputSystem::Get()
	{
		static InputSystem instance;
		return instance;
	}

	const char* InputSystem::TypeNameGet(InputActionType type)
	{
		switch (type)
		{
		case InputActionType::Bool: return "Bool";
		case InputActionType::Trigger: return "Trigger";
		case InputActionType::Axis1D: return "Axis1D";
		case InputActionType::Axis2D: return "Axis2D";
		}
		return "Bool";
	}

	const char* InputSystem::SourceNameGet(InputSourceType type)
	{
		switch (type)
		{
		case InputSourceType::Key: return "Key";
		case InputSourceType::MouseButton: return "MouseButton";
		case InputSourceType::GamepadButton: return "GamepadButton";
		case InputSourceType::GamepadAxis: return "GamepadAxis";
		case InputSourceType::MouseAxis: return "MouseAxis";
		}
		return "Key";
	}

	const char* InputSystem::ModifierNameGet(InputModifier modifier)
	{
		switch (modifier)
		{
		case InputModifier::Shift: return "Shift";
		case InputModifier::Ctrl: return "Ctrl";
		case InputModifier::Alt: return "Alt";
		case InputModifier::None:
		default: return "None";
		}
	}

	const char* InputSystem::CompositeNameGet(InputCompositeType composite)
	{
		return composite == InputCompositeType::Axis2DKeys ? "2D Keys (WASD)" : "None";
	}

	const char* InputSystem::BehaviorNameGet(InputActionBehavior behavior)
	{
		switch (behavior)
		{
		case InputActionBehavior::Normal: return "Normal";
		case InputActionBehavior::Hold: return "Hold";
		case InputActionBehavior::Tap: return "Tap";
		case InputActionBehavior::Repeat: return "Repeat";
		}
		return "Normal";
	}

	std::string InputSystem::KeyNameGet(int keyCode)
	{
		switch (keyCode)
		{
		case GLFW_KEY_SPACE: return "Space";
		case GLFW_KEY_APOSTROPHE: return "'";
		case GLFW_KEY_COMMA: return ",";
		case GLFW_KEY_MINUS: return "-";
		case GLFW_KEY_PERIOD: return ".";
		case GLFW_KEY_SLASH: return "/";
		case GLFW_KEY_0: case GLFW_KEY_1: case GLFW_KEY_2: case GLFW_KEY_3: case GLFW_KEY_4:
		case GLFW_KEY_5: case GLFW_KEY_6: case GLFW_KEY_7: case GLFW_KEY_8: case GLFW_KEY_9:
			return std::string(1, static_cast<char>('0' + (keyCode - GLFW_KEY_0)));
		case GLFW_KEY_ESCAPE: return "Escape";
		case GLFW_KEY_ENTER: return "Enter";
		case GLFW_KEY_TAB: return "Tab";
		case GLFW_KEY_BACKSPACE: return "Backspace";
		case GLFW_KEY_INSERT: return "Insert";
		case GLFW_KEY_DELETE: return "Delete";
		case GLFW_KEY_RIGHT: return "Right Arrow";
		case GLFW_KEY_LEFT: return "Left Arrow";
		case GLFW_KEY_DOWN: return "Down Arrow";
		case GLFW_KEY_UP: return "Up Arrow";
		case GLFW_KEY_PAGE_UP: return "Page Up";
		case GLFW_KEY_PAGE_DOWN: return "Page Down";
		case GLFW_KEY_HOME: return "Home";
		case GLFW_KEY_END: return "End";
		case GLFW_KEY_CAPS_LOCK: return "Caps Lock";
		case GLFW_KEY_F1: case GLFW_KEY_F2: case GLFW_KEY_F3: case GLFW_KEY_F4:
		case GLFW_KEY_F5: case GLFW_KEY_F6: case GLFW_KEY_F7: case GLFW_KEY_F8:
		case GLFW_KEY_F9: case GLFW_KEY_F10: case GLFW_KEY_F11: case GLFW_KEY_F12:
			return "F" + std::to_string(keyCode - GLFW_KEY_F1 + 1);
		case GLFW_KEY_LEFT_SHIFT: return "Left Shift";
		case GLFW_KEY_LEFT_CONTROL: return "Left Ctrl";
		case GLFW_KEY_LEFT_ALT: return "Left Alt";
		case GLFW_KEY_RIGHT_SHIFT: return "Right Shift";
		case GLFW_KEY_RIGHT_CONTROL: return "Right Ctrl";
		case GLFW_KEY_RIGHT_ALT: return "Right Alt";
		default: break;
		}
		if (keyCode >= GLFW_KEY_A && keyCode <= GLFW_KEY_Z)
			return std::string(1, static_cast<char>('A' + (keyCode - GLFW_KEY_A)));
		if (const char* name = glfwGetKeyName(keyCode, glfwGetKeyScancode(keyCode)))
			return name;
		return "Key " + std::to_string(keyCode);
	}

	std::string InputSystem::BindingLabelGet(const InputBinding& binding)
	{
		std::string label;
		if (binding.Modifier != InputModifier::None)
		{
			label += ModifierNameGet(binding.Modifier);
			label += "+";
		}
		switch (binding.Type)
		{
		case InputSourceType::Key:
			label += KeyNameGet(binding.Code);
			break;
		case InputSourceType::MouseButton:
			label += "Mouse " + std::to_string(binding.Code);
			break;
		case InputSourceType::GamepadButton:
			label += "Pad Button " + std::to_string(binding.Code);
			break;
		case InputSourceType::GamepadAxis:
			label += "Pad Axis " + std::to_string(binding.Code);
			break;
		case InputSourceType::MouseAxis:
			label += binding.Code == 1 ? "Mouse Y" : "Mouse X";
			break;
		}
		if (binding.Invert)
			label += " (Inv)";
		return label;
	}

	bool InputSystem::ModifierActiveGet(InputModifier modifier) const
	{
		const auto keyDown = [&](int key) {
			return InRange(key, static_cast<int>(m_Keys.size())) && m_Keys[static_cast<std::size_t>(key)] != 0;
		};
		switch (modifier)
		{
		case InputModifier::Shift: return keyDown(GLFW_KEY_LEFT_SHIFT) || keyDown(GLFW_KEY_RIGHT_SHIFT);
		case InputModifier::Ctrl: return keyDown(GLFW_KEY_LEFT_CONTROL) || keyDown(GLFW_KEY_RIGHT_CONTROL);
		case InputModifier::Alt: return keyDown(GLFW_KEY_LEFT_ALT) || keyDown(GLFW_KEY_RIGHT_ALT);
		case InputModifier::None:
		default: return true;
		}
	}

	bool InputSystem::ActionActive(const InputAction& action) const
	{
		if (!action.Enabled)
			return false;
		if (!action.DeviceProfile.empty() && action.DeviceProfile != "Default" &&
			action.DeviceProfile != m_DeviceProfile)
			return false;
		// Legacy/action rows without a context are always gameplay-active.
		if (action.Context.empty())
			return true;
		for (const InputContext& context : m_Contexts)
		{
			if (context.Name == action.Context)
				return context.Enabled;
		}
		return true;
	}

	void InputSystem::Reset()
	{
		m_Keys.fill(0);
		m_PrevKeys.fill(0);
		m_Mouse.fill(0);
		m_PrevMouse.fill(0);
		m_Buttons.fill(0);
		m_PrevButtons.fill(0);
		m_Axes.fill(0.0f);
		m_ConsumedTriggers.clear();
		m_Runtime.clear();
		m_DeviceProfile = "Default";
		m_Captured = {};
		m_MouseDeltaX = 0.0f;
		m_MouseDeltaY = 0.0f;
		m_CursorValid = false;
	}

	void InputSystem::Update(GLFWwindow* window, float deltaTime)
	{
		const float dt = (std::max)(0.0f, deltaTime);
		m_PrevKeys = m_Keys;
		m_PrevMouse = m_Mouse;
		m_PrevButtons = m_Buttons;
		m_Keys.fill(0);
		m_Mouse.fill(0);
		m_Buttons.fill(0);
		m_Axes.fill(0.0f);
		m_MouseDeltaX = 0.0f;
		m_MouseDeltaY = 0.0f;
		m_ConsumedTriggers.assign(m_Actions.size(), 0);
		m_Captured = {};

		if (!window)
			return;

		const int keyEnd = (std::min)(GLFW_KEY_LAST + 1, static_cast<int>(m_Keys.size()));
		for (int key = GLFW_KEY_SPACE; key < keyEnd; ++key)
			m_Keys[static_cast<std::size_t>(key)] = glfwGetKey(window, key) == GLFW_PRESS ? 1 : 0;
		const int mouseEnd = (std::min)(GLFW_MOUSE_BUTTON_LAST + 1, static_cast<int>(m_Mouse.size()));
		for (int button = 0; button < mouseEnd; ++button)
			m_Mouse[static_cast<std::size_t>(button)] = glfwGetMouseButton(window, button) == GLFW_PRESS ? 1 : 0;

		double cursorX = 0.0;
		double cursorY = 0.0;
		glfwGetCursorPos(window, &cursorX, &cursorY);
		if (m_CursorValid)
		{
			m_MouseDeltaX = static_cast<float>(cursorX - m_CursorX);
			m_MouseDeltaY = static_cast<float>(cursorY - m_CursorY);
		}
		m_CursorX = cursorX;
		m_CursorY = cursorY;
		m_CursorValid = true;

		// Only treat controllers with a known GLFW gamepad mapping as gamepads.
		// Raw HID devices (flight sticks, virtual pads) can report nonzero axes
		// at rest which would otherwise drive movement without user input.
		m_JoystickPresent = glfwJoystickIsGamepad(GLFW_JOYSTICK_1) == GLFW_TRUE;
		if (m_JoystickPresent)
		{
			GLFWgamepadstate gamepad{};
			if (glfwGetGamepadState(GLFW_JOYSTICK_1, &gamepad) == GLFW_TRUE)
			{
				for (int i = 0; i < GLFW_GAMEPAD_BUTTON_LAST + 1 &&
					i < static_cast<int>(m_Buttons.size()); ++i)
					m_Buttons[static_cast<std::size_t>(i)] = gamepad.buttons[i] == GLFW_PRESS ? 1 : 0;
				for (int i = 0; i < GLFW_GAMEPAD_AXIS_LAST + 1 &&
					i < static_cast<int>(m_Axes.size()); ++i)
					m_Axes[static_cast<std::size_t>(i)] = gamepad.axes[i];
			}
		}

		// Record one new key/button press for interactive binding capture.
		for (int key = GLFW_KEY_SPACE; key < keyEnd && !m_Captured.Available; ++key)
		{
			if (key == GLFW_KEY_LEFT_SHIFT || key == GLFW_KEY_RIGHT_SHIFT ||
				key == GLFW_KEY_LEFT_CONTROL || key == GLFW_KEY_RIGHT_CONTROL ||
				key == GLFW_KEY_LEFT_ALT || key == GLFW_KEY_RIGHT_ALT)
				continue;
			if (m_Keys[static_cast<std::size_t>(key)] && !m_PrevKeys[static_cast<std::size_t>(key)])
			{
				m_Captured.Available = true;
				m_Captured.Type = InputSourceType::Key;
				m_Captured.Code = key;
				break;
			}
		}
		for (int button = 0; button < mouseEnd && !m_Captured.Available; ++button)
		{
			if (m_Mouse[static_cast<std::size_t>(button)] && !m_PrevMouse[static_cast<std::size_t>(button)])
			{
				m_Captured.Available = true;
				m_Captured.Type = InputSourceType::MouseButton;
				m_Captured.Code = button;
				break;
			}
		}
		for (int button = 0; button < static_cast<int>(m_Buttons.size()) && !m_Captured.Available; ++button)
		{
			if (m_Buttons[static_cast<std::size_t>(button)] && !m_PrevButtons[static_cast<std::size_t>(button)])
			{
				m_Captured.Available = true;
				m_Captured.Type = InputSourceType::GamepadButton;
				m_Captured.Code = button;
				break;
			}
		}

		for (const InputAction& action : m_Actions)
		{
			if (!ActionActive(action))
				continue;
			ActionRuntime& runtime = m_Runtime[action.Name];
			runtime.TapPulse = (std::max)(0.0f, runtime.TapPulse - dt);
			runtime.HoldTriggered = (std::max)(0.0f, runtime.HoldTriggered - dt);
			const bool raw = RawPressedGet(action) || std::abs(RawValueGet(action)) > 0.01f;
			if (raw)
			{
				if (!runtime.WasPressed)
				{
					runtime.HeldTime = 0.0f;
					runtime.RepeatTimer = 0.0f;
				}
				runtime.HeldTime += dt;
				runtime.WasPressed = true;
				if (action.Behavior == InputActionBehavior::Hold)
				{
					if (runtime.HeldTime >= (std::max)(0.0f, action.HoldThreshold))
						runtime.HoldTriggered = 0.05f;
				}
				else if (action.Behavior == InputActionBehavior::Repeat)
				{
					runtime.RepeatTimer += dt;
					const float interval = (std::max)(0.01f, action.RepeatInterval);
					if (runtime.RepeatTimer >= interval)
					{
						runtime.HoldTriggered = 0.05f;
						runtime.RepeatTimer = 0.0f;
					}
				}
			}
			else
			{
				if (runtime.WasPressed && action.Behavior == InputActionBehavior::Tap &&
					runtime.HeldTime <= (std::max)(0.0f, action.HoldThreshold))
					runtime.TapPulse = 0.15f;
				runtime.WasPressed = false;
				runtime.HeldTime = 0.0f;
				runtime.RepeatTimer = 0.0f;
			}
		}
	}

	InputCapture InputSystem::CapturePoll()
	{
		InputCapture capture = m_Captured;
		m_Captured = {};
		return capture;
	}

	void InputSystem::ActionsEnsureDefaults()
	{
		const auto ensure = [&](const char* name, InputActionType type) -> InputAction& {
			if (InputAction* existing = ActionFind(name))
				return *existing;
			const int index = ActionAdd(name, type);
			return m_Actions[static_cast<std::size_t>((std::max)(0, index))];
		};
		auto& move = ensure("Move", InputActionType::Axis2D);
		move.Context = "Gameplay";
		move.Composite = InputCompositeType::Axis2DKeys;
		move.CompositeKeys = { GLFW_KEY_W, GLFW_KEY_S, GLFW_KEY_A, GLFW_KEY_D };
		move.DeadZone = 0.2f;
		if (move.Bindings.empty())
		{
			InputBinding stickX; stickX.Type = InputSourceType::GamepadAxis; stickX.Code = 0; stickX.Component = 0;
			InputBinding stickY; stickY.Type = InputSourceType::GamepadAxis; stickY.Code = 1; stickY.Component = 1;
			// GLFW reports left-stick up as -1; the movement basis uses +Y forward.
			stickY.Scale = -1.0f;
			move.Bindings.push_back(stickX);
			move.Bindings.push_back(stickY);
		}
		auto& look = ensure("Look", InputActionType::Axis2D);
		look.Context = "Gameplay";
		look.DeadZone = 0.15f;
		if (look.Bindings.empty())
		{
			InputBinding right; right.Type = InputSourceType::Key; right.Code = GLFW_KEY_RIGHT; right.Component = 0;
			InputBinding left; left.Type = InputSourceType::Key; left.Code = GLFW_KEY_LEFT; left.Component = 0; left.Scale = -1.0f;
			InputBinding up; up.Type = InputSourceType::Key; up.Code = GLFW_KEY_UP; up.Component = 1;
			InputBinding down; down.Type = InputSourceType::Key; down.Code = GLFW_KEY_DOWN; down.Component = 1; down.Scale = -1.0f;
			InputBinding stickX; stickX.Type = InputSourceType::GamepadAxis; stickX.Code = 2; stickX.Component = 0;
			InputBinding stickY; stickY.Type = InputSourceType::GamepadAxis; stickY.Code = 3; stickY.Component = 1;
			InputBinding mouseX; mouseX.Type = InputSourceType::MouseAxis; mouseX.Code = 0; mouseX.Component = 0; mouseX.Scale = 0.12f;
			InputBinding mouseY; mouseY.Type = InputSourceType::MouseAxis; mouseY.Code = 1; mouseY.Component = 1; mouseY.Scale = 0.12f;
			look.Bindings = { right, left, up, down, stickX, stickY, mouseX, mouseY };
		}
		auto& jump = ensure("Jump", InputActionType::Bool);
		jump.Context = "Gameplay";
		if (jump.Bindings.empty())
		{
			InputBinding space; space.Type = InputSourceType::Key; space.Code = GLFW_KEY_SPACE;
			InputBinding padA; padA.Type = InputSourceType::GamepadButton; padA.Code = 0;
			jump.Bindings = { space, padA };
		}
		auto& sprint = ensure("Sprint", InputActionType::Bool);
		sprint.Context = "Gameplay";
		if (sprint.Bindings.empty())
		{
			InputBinding shift; shift.Type = InputSourceType::Key; shift.Code = GLFW_KEY_LEFT_SHIFT;
			InputBinding padRun; padRun.Type = InputSourceType::GamepadButton; padRun.Code = 7;
			sprint.Bindings = { shift, padRun };
		}
		auto& crouch = ensure("Crouch", InputActionType::Bool);
		crouch.Context = "Gameplay";
		if (crouch.Bindings.empty())
		{
			InputBinding ctrl; ctrl.Type = InputSourceType::Key; ctrl.Code = GLFW_KEY_LEFT_CONTROL;
			InputBinding padB; padB.Type = InputSourceType::GamepadButton; padB.Code = 1;
			crouch.Bindings = { ctrl, padB };
		}
		auto& slide = ensure("Slide", InputActionType::Bool);
		slide.Context = "Gameplay";
		if (slide.Bindings.empty())
		{
			InputBinding key; key.Type = InputSourceType::Key; key.Code = GLFW_KEY_C;
			InputBinding pad; pad.Type = InputSourceType::GamepadButton; pad.Code = 2;
			slide.Bindings = { key, pad };
		}
		auto& dropThrough = ensure("DropThrough", InputActionType::Trigger);
		dropThrough.Context = "Gameplay";
		if (dropThrough.Bindings.empty())
		{
			InputBinding key; key.Type = InputSourceType::Key; key.Code = GLFW_KEY_X;
			InputBinding pad; pad.Type = InputSourceType::GamepadButton; pad.Code = 13;
			dropThrough.Bindings = { key, pad };
		}
		auto& interact = ensure("Interact", InputActionType::Trigger);
		interact.Context = "Gameplay";
		if (interact.Bindings.empty())
		{
			InputBinding key; key.Type = InputSourceType::Key; key.Code = GLFW_KEY_E;
			InputBinding pad; pad.Type = InputSourceType::GamepadButton; pad.Code = 3;
			interact.Bindings = { key, pad };
		}
		auto& aim = ensure("Aim", InputActionType::Bool);
		aim.Context = "Gameplay";
		if (aim.Bindings.empty())
		{
			InputBinding mouse; mouse.Type = InputSourceType::MouseButton; mouse.Code = 1;
			InputBinding pad; pad.Type = InputSourceType::GamepadButton; pad.Code = 6;
			aim.Bindings = { mouse, pad };
		}
		ContextsEnsureFromActions();
	}

	void InputSystem::ActionsSet(std::vector<InputAction> actions)
	{
		m_Actions = std::move(actions);
		m_ConsumedTriggers.assign(m_Actions.size(), 0);
		ContextsEnsureFromActions();
	}

	void InputSystem::ContextsEnsureFromActions()
	{
		if (m_Contexts.empty())
			m_Contexts.push_back(InputContext{ "Gameplay", true });
		auto ensureContext = [&](const std::string& name) {
			if (name.empty())
				return;
			for (const InputContext& context : m_Contexts)
			{
				if (context.Name == name)
					return;
			}
			m_Contexts.push_back(InputContext{ name, true });
		};
		ensureContext("Gameplay");
		for (const InputAction& action : m_Actions)
			ensureContext(action.Context);
	}

	void InputSystem::ContextsSet(std::vector<InputContext> contexts)
	{
		m_Contexts = std::move(contexts);
		ContextsEnsureFromActions();
	}

	bool InputSystem::ContextSetEnabled(const std::string& name, bool enabled)
	{
		for (InputContext& context : m_Contexts)
		{
			if (context.Name == name)
			{
				context.Enabled = enabled;
				return true;
			}
		}
		m_Contexts.push_back(InputContext{ name, enabled });
		return true;
	}

	bool InputSystem::ContextEnabledGet(const std::string& name) const
	{
		for (const InputContext& context : m_Contexts)
		{
			if (context.Name == name)
				return context.Enabled;
		}
		return true;
	}

	int InputSystem::ActionAdd(const std::string& name, InputActionType type)
	{
		if (name.empty())
			return -1;
		if (const int existing = static_cast<int>(std::find_if(m_Actions.begin(), m_Actions.end(),
			[&](const InputAction& action) { return action.Name == name; }) - m_Actions.begin());
			existing < static_cast<int>(m_Actions.size()))
		{
			return existing;
		}
		InputAction action;
		action.Name = name;
		action.Type = type;
		m_Actions.push_back(std::move(action));
		ContextsEnsureFromActions();
		return static_cast<int>(m_Actions.size()) - 1;
	}

	bool InputSystem::ActionRemove(const std::string& name)
	{
		const auto it = std::find_if(m_Actions.begin(), m_Actions.end(),
			[&](const InputAction& action) { return action.Name == name; });
		if (it == m_Actions.end())
			return false;
		m_Actions.erase(it);
		if (m_ConsumedTriggers.size() > m_Actions.size())
			m_ConsumedTriggers.resize(m_Actions.size());
		return true;
	}

	InputAction* InputSystem::ActionFind(const std::string& name)
	{
		for (InputAction& action : m_Actions)
		{
			if (action.Name == name)
				return &action;
		}
		return nullptr;
	}

	const InputAction* InputSystem::ActionFind(const std::string& name) const
	{
		for (const InputAction& action : m_Actions)
		{
			if (action.Name == name)
				return &action;
		}
		return nullptr;
	}

	bool InputSystem::ActionRebind(const std::string& name, int bindingIndex, InputSourceType type,
		int code, int component)
	{
		InputAction* action = ActionFind(name);
		if (!action || bindingIndex < 0)
			return false;
		if (bindingIndex >= static_cast<int>(action->Bindings.size()))
			action->Bindings.resize(static_cast<std::size_t>(bindingIndex) + 1);
		InputBinding& binding = action->Bindings[static_cast<std::size_t>(bindingIndex)];
		binding.Type = type;
		binding.Code = code;
		if (type == InputSourceType::MouseAxis || type == InputSourceType::GamepadAxis)
			binding.Component = component;
		return true;
	}

	bool InputSystem::ActionEnabledSet(const std::string& name, bool enabled)
	{
		InputAction* action = ActionFind(name);
		if (!action)
			return false;
		action->Enabled = enabled;
		return true;
	}

	bool InputSystem::SourceValueGet(const InputBinding& binding, float& value) const
	{
		value = 0.0f;
		if (!ModifierActiveGet(binding.Modifier))
			return true;
		switch (binding.Type)
		{
		case InputSourceType::Key:
			if (InRange(binding.Code, static_cast<int>(m_Keys.size())))
				value = m_Keys[static_cast<std::size_t>(binding.Code)] ? 1.0f : 0.0f;
			break;
		case InputSourceType::MouseButton:
			if (InRange(binding.Code, static_cast<int>(m_Mouse.size())))
				value = m_Mouse[static_cast<std::size_t>(binding.Code)] ? 1.0f : 0.0f;
			break;
		case InputSourceType::GamepadButton:
			if (InRange(binding.Code, static_cast<int>(m_Buttons.size())))
				value = m_Buttons[static_cast<std::size_t>(binding.Code)] ? 1.0f : 0.0f;
			break;
		case InputSourceType::GamepadAxis:
			if (InRange(binding.Code, static_cast<int>(m_Axes.size())))
				value = m_Axes[static_cast<std::size_t>(binding.Code)];
			break;
		case InputSourceType::MouseAxis:
			value = binding.Code == 1 ? m_MouseDeltaY : m_MouseDeltaX;
			break;
		}
		value *= binding.Scale;
		if (binding.Invert)
			value = -value;
		return true;
	}

	bool InputSystem::SourcePressedGet(const InputBinding& binding) const
	{
		if (!ModifierActiveGet(binding.Modifier))
			return false;
		switch (binding.Type)
		{
		case InputSourceType::Key:
			if (InRange(binding.Code, static_cast<int>(m_Keys.size())))
				return m_Keys[static_cast<std::size_t>(binding.Code)] && !m_PrevKeys[static_cast<std::size_t>(binding.Code)];
			break;
		case InputSourceType::MouseButton:
			if (InRange(binding.Code, static_cast<int>(m_Mouse.size())))
				return m_Mouse[static_cast<std::size_t>(binding.Code)] && !m_PrevMouse[static_cast<std::size_t>(binding.Code)];
			break;
		case InputSourceType::GamepadButton:
			if (InRange(binding.Code, static_cast<int>(m_Buttons.size())))
				return m_Buttons[static_cast<std::size_t>(binding.Code)] && !m_PrevButtons[static_cast<std::size_t>(binding.Code)];
			break;
		case InputSourceType::GamepadAxis:
			if (InRange(binding.Code, static_cast<int>(m_Axes.size())))
				return std::abs(m_Axes[static_cast<std::size_t>(binding.Code)]) > 0.5f;
			break;
		case InputSourceType::MouseAxis:
			return std::abs(binding.Code == 1 ? m_MouseDeltaY : m_MouseDeltaX) > 2.0f;
		}
		return false;
	}

	bool InputSystem::ChordActive(const InputAction& action) const
	{
		if (action.RequiredHeldAction.empty() || action.RequiredHeldAction == action.Name)
			return true;
		const InputAction* chord = ActionFind(action.RequiredHeldAction);
		if (!chord || !ActionActive(*chord) || !ChordActive(*chord))
			return false;
		if (chord->Type == InputActionType::Axis2D)
		{
			float x = 0.0f;
			float y = 0.0f;
			Raw2DGet(*chord, x, y);
			return std::sqrt(x * x + y * y) > 0.5f;
		}
		return std::abs(RawValueGet(*chord)) > 0.5f || RawPressedGet(*chord);
	}

	float InputSystem::RawValueGet(const InputAction& action, int component) const
	{
		if (action.Type == InputActionType::Axis2D)
		{
			float x = 0.0f;
			float y = 0.0f;
			Raw2DGet(action, x, y);
			return component == 1 ? y : x;
		}
		float result = 0.0f;
		for (const InputBinding& binding : action.Bindings)
		{
			float value = 0.0f;
			if (!SourceValueGet(binding, value))
				continue;
			if (action.Type == InputActionType::Bool || action.Type == InputActionType::Trigger)
				result = (std::max)(result, std::abs(value) > 0.01f ? 1.0f : 0.0f);
			else
				result += value;
		}
		return result;
	}

	void InputSystem::Raw2DGet(const InputAction& action, float& x, float& y) const
	{
		x = 0.0f;
		y = 0.0f;
		if (action.Composite == InputCompositeType::Axis2DKeys)
		{
			const auto keyValue = [&](int key) {
				return InRange(key, static_cast<int>(m_Keys.size()))
					? (m_Keys[static_cast<std::size_t>(key)] ? 1.0f : 0.0f) : 0.0f;
			};
			y += keyValue(action.CompositeKeys[0]) - keyValue(action.CompositeKeys[1]);
			x += keyValue(action.CompositeKeys[3]) - keyValue(action.CompositeKeys[2]);
		}
		for (const InputBinding& binding : action.Bindings)
		{
			float value = 0.0f;
			if (!SourceValueGet(binding, value))
				continue;
			if (binding.Component == 1)
				y += value;
			else
				x += value;
		}
		if (action.Composite == InputCompositeType::Axis2DKeys)
		{
			x = glm::clamp(x, -1.0f, 1.0f);
			y = glm::clamp(y, -1.0f, 1.0f);
		}
	}

	bool InputSystem::RawPressedGet(const InputAction& action) const
	{
		if (action.Type == InputActionType::Bool || action.Type == InputActionType::Trigger)
		{
			for (const InputBinding& binding : action.Bindings)
			{
				if (SourcePressedGet(binding))
					return true;
			}
			return false;
		}
		float x = 0.0f;
		float y = 0.0f;
		Raw2DGet(action, x, y);
		return std::sqrt(x * x + y * y) > 0.01f;
	}

	float InputSystem::ValueGet(const std::string& name, int component) const
	{
		const InputAction* action = ActionFind(name);
		if (!action || !ActionActive(*action) || !ChordActive(*action))
			return 0.0f;
		float result = RawValueGet(*action, component);
		if (const auto runtimeIt = m_Runtime.find(action->Name); runtimeIt != m_Runtime.end())
		{
			if (action->Behavior == InputActionBehavior::Hold &&
				runtimeIt->second.HeldTime < (std::max)(0.0f, action->HoldThreshold))
				return 0.0f;
			if (action->Behavior == InputActionBehavior::Tap && runtimeIt->second.TapPulse <= 0.0f)
				return 0.0f;
		}
		if (std::abs(result) < action->DeadZone)
			result = 0.0f;
		if (std::abs(result) > 0.0001f)
		{
			const float exponent = (std::max)(0.1f, action->ResponseExponent);
			result = std::copysign(std::pow(std::abs(result), exponent), result);
		}
		return result;
	}

	void InputSystem::Value2DGet(const std::string& name, float& x, float& y) const
	{
		x = 0.0f;
		y = 0.0f;
		const InputAction* action = ActionFind(name);
		if (!action || !ActionActive(*action) || !ChordActive(*action))
			return;
		Raw2DGet(*action, x, y);
		const float length = std::sqrt(x * x + y * y);
		const float deadZone = glm::clamp(action->DeadZone, 0.0f, 0.95f);
		if (length <= deadZone)
		{
			x = 0.0f;
			y = 0.0f;
			return;
		}
		const float scaled = glm::clamp((length - deadZone) / (1.0f - deadZone), 0.0f, 1.0f);
		const float exponent = (std::max)(0.1f, action->ResponseExponent);
		const float curved = std::pow(scaled, exponent);
		x = x / length * curved;
		y = y / length * curved;
	}

	bool InputSystem::PressedGet(const std::string& name) const
	{
		const InputAction* action = ActionFind(name);
		if (!action || !ActionActive(*action) || !ChordActive(*action))
			return false;
		const auto runtimeIt = m_Runtime.find(action->Name);
		if (action->Behavior == InputActionBehavior::Tap)
			return runtimeIt != m_Runtime.end() && runtimeIt->second.TapPulse > 0.0f;
		if (action->Behavior == InputActionBehavior::Hold || action->Behavior == InputActionBehavior::Repeat)
			return runtimeIt != m_Runtime.end() && runtimeIt->second.HoldTriggered > 0.0f;
		if (action->Type == InputActionType::Bool || action->Type == InputActionType::Trigger)
			return RawPressedGet(*action);
		return std::abs(RawValueGet(*action)) > 0.01f;
	}

	int InputSystem::BindingConflictActionGet(const std::string& actionName, int bindingIndex) const
	{
		const InputAction* action = ActionFind(actionName);
		if (!action || bindingIndex < 0 || bindingIndex >= static_cast<int>(action->Bindings.size()))
			return -1;
		const InputBinding& binding = action->Bindings[static_cast<std::size_t>(bindingIndex)];
		for (int index = 0; index < static_cast<int>(m_Actions.size()); ++index)
		{
			const InputAction& other = m_Actions[static_cast<std::size_t>(index)];
			if (other.Name == actionName || !other.Enabled)
				continue;
			for (const InputBinding& candidate : other.Bindings)
			{
				if (candidate.Type == binding.Type && candidate.Code == binding.Code &&
					candidate.Component == binding.Component && candidate.Modifier == binding.Modifier)
					return index;
			}
		}
		return -1;
	}

	bool InputSystem::DeviceProfileSet(const std::string& profile)
	{
		m_DeviceProfile = profile.empty() ? "Default" : profile;
		m_Runtime.clear();
		return true;
	}

	bool InputSystem::TriggerConsume(const std::string& name)
	{
		for (std::size_t index = 0; index < m_Actions.size(); ++index)
		{
			if (m_Actions[index].Name != name)
				continue;
			if (index < m_ConsumedTriggers.size() && m_ConsumedTriggers[index])
				return false;
			if (!PressedGet(name))
				return false;
			if (m_ConsumedTriggers.size() < m_Actions.size())
				m_ConsumedTriggers.resize(m_Actions.size(), 0);
			m_ConsumedTriggers[index] = 1;
			return true;
		}
		return false;
	}
}
