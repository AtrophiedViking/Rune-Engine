#version 450

layout(location = 0) in vec4 color;
layout(location = 0) out vec4 fragColor;

// Debug fragment shader - outputs the interpolated vertex color
void main()
{
    fragColor = color;
}
