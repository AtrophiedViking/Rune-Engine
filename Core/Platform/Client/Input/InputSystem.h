#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct GLFWwindow;

namespace Rune
{
	enum class InputActionType
	{
		Bool,
		Trigger,
		Axis1D,
		Axis2D,
	};

	enum class InputSourceType
	{
		Key,
		MouseButton,
		GamepadButton,
		GamepadAxis,
		MouseAxis,
	};

	enum class InputModifier : std::uint8_t
	{
		None,
		Shift,
		Ctrl,
		Alt,
	};

	enum class InputCompositeType : std::uint8_t
	{
		None,
		Axis2DKeys,
	};

	enum class InputActionBehavior : std::uint8_t
	{
		Normal,
		Hold,
		Tap,
		Repeat,
	};

	struct InputBinding
	{
		InputSourceType Type = InputSourceType::Key;
		int Code = 0;
		int Component = 0; // Axis2D component (0 = X, 1 = Y)
		float Scale = 1.0f;
		bool Invert = false;
		InputModifier Modifier = InputModifier::None;
	};

	struct InputAction
	{
		std::string Name = "Action";
		InputActionType Type = InputActionType::Bool;
		std::vector<InputBinding> Bindings;
		std::string Context = "Gameplay";
		std::string DeviceProfile = "Default";
		std::string RequiredHeldAction; // Optional chord gate (another action).
		bool Enabled = true;
		float DeadZone = 0.2f;
		float ResponseExponent = 1.0f;
		InputActionBehavior Behavior = InputActionBehavior::Normal;
		float HoldThreshold = 0.35f;
		float RepeatInterval = 0.12f;
		InputCompositeType Composite = InputCompositeType::None;
		// Axis2D composite keys: up, down, left, right.
		std::array<int, 4> CompositeKeys{ 87, 83, 65, 68 }; // W, S, A, D
	};

	struct InputContext
	{
		std::string Name = "Gameplay";
		bool Enabled = true;
	};

	struct InputCapture
	{
		bool Available = false;
		InputSourceType Type = InputSourceType::Key;
		int Code = 0;
	};

	// Polling input abstraction used by scripts and native gameplay behaviors.
	// Actions are project data; bindings map keyboard/mouse/gamepad sources to
	// named Bool, Trigger, Axis1D and Axis2D values. Actions live in named
	// contexts that can be enabled/disabled at runtime, and bindings can be
	// rebound interactively or by script.
	class InputSystem
	{
	public:
		static InputSystem& Get();

		void Update(GLFWwindow* window, float deltaTime);
		void Reset();
		void ActionsEnsureDefaults();

		std::vector<InputAction>& ActionsGet() { return m_Actions; }
		const std::vector<InputAction>& ActionsGet() const { return m_Actions; }
		void ActionsSet(std::vector<InputAction> actions);

		std::vector<InputContext>& ContextsGet() { return m_Contexts; }
		const std::vector<InputContext>& ContextsGet() const { return m_Contexts; }
		void ContextsSet(std::vector<InputContext> contexts);
		bool ContextSetEnabled(const std::string& name, bool enabled);
		bool ContextEnabledGet(const std::string& name) const;
		void ContextsEnsureFromActions();

		int ActionAdd(const std::string& name, InputActionType type);
		bool ActionRemove(const std::string& name);
		InputAction* ActionFind(const std::string& name);
		const InputAction* ActionFind(const std::string& name) const;
		bool ActionRebind(const std::string& name, int bindingIndex, InputSourceType type,
			int code, int component = 0);
		bool ActionEnabledSet(const std::string& name, bool enabled);

		float ValueGet(const std::string& name, int component = 0) const;
		void Value2DGet(const std::string& name, float& x, float& y) const;
		bool PressedGet(const std::string& name) const;
		bool TriggerConsume(const std::string& name);

		// Returns and consumes the most recent key/mouse/gamepad-button press
		// while interactive binding capture is active.
		InputCapture CapturePoll();

		static const char* TypeNameGet(InputActionType type);
		static const char* SourceNameGet(InputSourceType type);
		static const char* ModifierNameGet(InputModifier modifier);
		static const char* CompositeNameGet(InputCompositeType composite);
		static const char* BehaviorNameGet(InputActionBehavior behavior);
		static std::string KeyNameGet(int keyCode);
		static std::string BindingLabelGet(const InputBinding& binding);
		// Rebind conflicts and per-device profile helpers.
		int BindingConflictActionGet(const std::string& actionName, int bindingIndex) const;
		bool DeviceProfileSet(const std::string& profile);

	private:
		struct ActionRuntime
		{
			float HeldTime = 0.0f;
			float RepeatTimer = 0.0f;
			float TapPulse = 0.0f;
			float HoldTriggered = 0.0f;
			bool WasPressed = false;
		};
		bool ActionActive(const InputAction& action) const;
		bool ChordActive(const InputAction& action) const;
		float RawValueGet(const InputAction& action, int component = 0) const;
		void Raw2DGet(const InputAction& action, float& x, float& y) const;
		bool RawPressedGet(const InputAction& action) const;
		bool SourceValueGet(const InputBinding& binding, float& value) const;
		bool SourcePressedGet(const InputBinding& binding) const;
		bool ModifierActiveGet(InputModifier modifier) const;

		std::vector<InputAction> m_Actions;
		std::string m_DeviceProfile = "Default";
		std::unordered_map<std::string, ActionRuntime> m_Runtime;
		std::vector<InputContext> m_Contexts;
		std::array<uint8_t, 512> m_Keys{};
		std::array<uint8_t, 512> m_PrevKeys{};
		std::array<uint8_t, 16> m_Mouse{};
		std::array<uint8_t, 16> m_PrevMouse{};
		std::array<uint8_t, 32> m_Buttons{};
		std::array<uint8_t, 32> m_PrevButtons{};
		std::array<float, 16> m_Axes{};
		std::vector<uint8_t> m_ConsumedTriggers;
		bool m_JoystickPresent = false;
		double m_CursorX = 0.0;
		double m_CursorY = 0.0;
		bool m_CursorValid = false;
		float m_MouseDeltaX = 0.0f;
		float m_MouseDeltaY = 0.0f;
		InputCapture m_Captured;
	};

	InputSystem& InputSystemGet();
}
