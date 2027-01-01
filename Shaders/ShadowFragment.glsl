#version 450
// Depth-only passes have no color attachments; omit the G-buffer MRT outputs.
#define DEPTH_ONLY_PASS
#include "LightingCommon.glsl"

// Depth-only directional shadow caster. Only alpha-masked materials need to
// sample their base color; opaque and blended materials keep the depth.
void main()
{
    if (material.alphaMode != ALPHA_MODE_MASK)
        return;
    vec4 baseColor = material.baseColorFactor;
    if (MaterialHasTexture(SLOT_BASE_COLOR))
        baseColor *= texture(baseColorTexture, MaterialUvGet(SLOT_BASE_COLOR));
    if (baseColor.a < material.alphaCutoff)
        discard;
}
