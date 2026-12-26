#pragma once
#include <glm/glm.hpp>
#include <stdint.h>
#include "Layer.h"
#include "InputEvents.h"
#include "WindowEvents.h"

class MenuLayer : public Rune::Layer
{
public:
	MenuLayer();
	virtual ~MenuLayer();

	virtual void OnEvent(Rune::Event& event) override;
	virtual void OnUpdate(float ts) override;
	virtual void OnRender() override;
	void OnImGuiRender() override;

private:
	bool OnMouseMoved(Rune::MouseMovedEvent& event);

	bool OnKeyPressed(Rune::KeyPressedEvent& event);

};
