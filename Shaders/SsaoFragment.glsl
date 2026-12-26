#version 450
#include "SceneCommon.glsl"

layout(location = 0) out vec4 fragColor;

// Screen-space ambient occlusion from the opaque depth buffer. World-space
// positions are reconstructed with the inverse view-projection; a per-pixel
// rotated hemisphere kernel estimates how much nearby geometry occludes the
// hemisphere around each fragment.

const int SSAO_SAMPLES = 16;

vec3 WorldPositionFromDepth(vec2 uv, float depth)
{
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = scene.inverseViewProjection * clip;
    return world.xyz / world.w;
}

float InterleavedGradientNoise(vec2 pixel)
{
    vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
    return fract(magic.z * fract(dot(pixel, magic.xy)));
}

void main()
{
    if (scene.aoParams.x < 0.5)
    {
        fragColor = vec4(1.0);
        return;
    }

    vec2 uv = gl_FragCoord.xy / vec2(textureSize(depthTexture, 0));
    float depth = texture(depthTexture, uv).r;
    if (depth >= 0.9999)
    {
        // Background / sky pixel: nothing to occlude.
        fragColor = vec4(1.0);
        return;
    }

    vec3 position = WorldPositionFromDepth(uv, depth);
    vec3 normal = normalize(cross(dFdx(position), dFdy(position)));
    vec3 toCamera = scene.cameraPosition.xyz - position;
    if (dot(normal, toCamera) < 0.0)
        normal = -normal;

    vec3 up = abs(normal.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 basisT = normalize(cross(up, normal));
    vec3 basisB = cross(normal, basisT);

    const float radius = scene.aoParams.y;
    const float bias = scene.aoParams.z;
    const float baseAngle = InterleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;

    float occlusion = 0.0;
    for (int i = 0; i < SSAO_SAMPLES; ++i)
    {
        const float t = (float(i) + 0.5) / float(SSAO_SAMPLES);
        const float phi = baseAngle + float(i) * 2.39996323; // golden angle spiral
        const float r = sqrt(t);
        const float z = sqrt(max(1.0 - r * r, 0.0));
        const float scale = mix(0.15, 1.0, t * t) * radius;
        vec3 sampleWorld = position + (basisT * (r * cos(phi)) + basisB * (r * sin(phi)) + normal * z) * scale;

        vec4 clip = scene.viewProjection * vec4(sampleWorld, 1.0);
        if (clip.w <= 0.0)
            continue;
        vec2 sampleUv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(sampleUv, vec2(0.0))) || any(greaterThan(sampleUv, vec2(1.0))))
            continue;

        float sampleDepth = texture(depthTexture, sampleUv).r;
        vec3 scenePosition = WorldPositionFromDepth(sampleUv, sampleDepth);
        float sceneDistance = length(scenePosition - scene.cameraPosition.xyz);
        float sampleDistance = length(sampleWorld - scene.cameraPosition.xyz);
        float range = smoothstep(0.0, 1.0, radius / max(distance(position, scenePosition), 0.0001));
        if (sceneDistance < sampleDistance - bias)
            occlusion += range;
    }

    float ao = 1.0 - (occlusion / float(SSAO_SAMPLES)) * scene.aoParams.w;
    fragColor = vec4(vec3(clamp(ao, 0.0, 1.0)), 1.0);
}
