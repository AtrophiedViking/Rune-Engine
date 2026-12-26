#version 450
#include "LightingCommon.glsl"

layout(location = 0) out vec4 fragColor;

void main()
{
    Surface surface = SurfaceGet();
    if (SurfaceAlphaDiscard(surface))
        discard;
    GbufferWrite(surface);
    fragColor = DisplayColorGet(surface.baseColor, SurfaceOutputAlphaGet(surface));
}
