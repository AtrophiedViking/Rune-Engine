#version 450
#include "SceneCommon.glsl"

layout(location = 0) in vec2 inNdc;
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 gbufferNormalRoughness;
layout(location = 2) out vec4 gbufferAlbedoMetallic;
layout(location = 3) out vec4 gbufferOcclusion;

vec2 DirectionToEquirect(vec3 direction)
{
    return vec2(
        atan(direction.z, direction.x) / (2.0 * PI) + 0.5,
        acos(clamp(direction.y, -1.0, 1.0)) / PI);
}

void main()
{
    // Sky pixels carry no G-buffer surface; keep the extra targets defined.
    gbufferNormalRoughness = vec4(0.0, 0.0, 1.0, 1.0);
    gbufferAlbedoMetallic = vec4(0.0);
    gbufferOcclusion = vec4(1.0);

    if (scene.environmentParams.x < 0.5)
    {
        fragColor = vec4(0.07, 0.08, 0.10, 1.0);
        return;
    }

    vec4 farPoint = scene.inverseViewProjection * vec4(inNdc, 1.0, 1.0);
    vec3 direction = normalize(farPoint.xyz / farPoint.w - scene.cameraPosition.xyz);
    vec3 color = texture(environmentMap, DirectionToEquirect(direction)).rgb * scene.environmentParams.z;
    fragColor = DisplayColorGet(color, 1.0);
}
