#version 450

layout(location = 0) out vec4 color;

// Debug vertex shader - renders a triangle in clip space
void main()
{
    // Generate a triangle covering the screen
    float x = gl_VertexIndex % 2 * 2.0 - 1.0;
    float y = gl_VertexIndex / 2 * 2.0 - 1.0;
    
    gl_Position = vec4(x, y, 0.0, 1.0);
    
    // Set debug color (bright blue)
    color = vec4(0.0, 0.5, 1.0, 1.0);
}
