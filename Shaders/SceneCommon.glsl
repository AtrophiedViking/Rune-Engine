#ifndef SCENE_COMMON_GLSL
#define SCENE_COMMON_GLSL

struct DirectionalLight
{
    vec4 directionAndIntensity;
    vec4 color;
};

// Layout mirrors SceneUniforms in LightingPipeline.h (std140, 528 bytes).
layout(set = 0, binding = 0) uniform SceneUniforms
{
    vec4 cameraPosition;
    vec4 ambientColor;
    ivec4 lightCount;
    DirectionalLight lights[8];
    mat4 viewProjection;
    mat4 shadowViewProjection;
    vec4 shadowParams;       // x: enabled, y: depth bias, z: normal bias, w: texel size
    vec4 environmentParams;  // x: IBL enabled, y: prefiltered max mip, z: intensity
    mat4 inverseViewProjection;
    vec4 aoParams;           // x: SSAO enabled, y: world radius, z: bias, w: intensity
    vec4 giParams;           // x: GI max ray distance, y: GI intensity
} scene;

// Copy of the opaque render pass, sampled by transmissive materials for refraction.
layout(set = 0, binding = 1) uniform sampler2D sceneColorTexture;
// Directional shadow map (light-space depth in [0, 1]).
layout(set = 0, binding = 2) uniform sampler2D shadowMap;
// Split-sum image-based lighting inputs.
layout(set = 0, binding = 3) uniform samplerCube irradianceMap;
layout(set = 0, binding = 4) uniform samplerCube prefilteredMap;
layout(set = 0, binding = 5) uniform sampler2D brdfLut;
// Equirectangular HDR environment used for the sky background.
layout(set = 0, binding = 6) uniform sampler2D environmentMap;
// Screen-space ambient occlusion (R8) and the opaque depth buffer it is derived from.
layout(set = 0, binding = 7) uniform sampler2D aoTexture;
layout(set = 0, binding = 8) uniform sampler2D depthTexture;

const float PI = 3.14159265359;

void LightGet(int index, out vec3 lightDirection, out vec3 lightColor, out float intensity)
{
    vec3 direction = scene.lights[index].directionAndIntensity.xyz;
    float lengthSquared = dot(direction, direction);
    lightDirection = lengthSquared > 0.000001 ? -direction * inversesqrt(lengthSquared) : vec3(0.0, 1.0, 0.0);
    lightColor = scene.lights[index].color.rgb;
    intensity = scene.lights[index].directionAndIntensity.w;
}

vec3 AmbientRadianceGet()
{
    return scene.ambientColor.rgb * scene.ambientColor.a;
}

// The offscreen viewport target is UNORM; encode linear lighting for display.
vec4 DisplayColorGet(vec3 linearColor, float alpha)
{
    vec3 clamped = clamp(linearColor, 0.0, 1.0);
    return vec4(pow(clamped, vec3(1.0 / 2.2)), alpha);
}

#endif
