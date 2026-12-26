#version 450

layout(location = 0) out vec2 outNdc;

void main()
{
    // Fullscreen triangle covering the viewport.
    vec2 position = vec2(
        gl_VertexIndex == 1 ? 3.0 : -1.0,
        gl_VertexIndex == 2 ? 3.0 : -1.0);
    outNdc = position;
    gl_Position = vec4(position, 1.0, 1.0);
}
