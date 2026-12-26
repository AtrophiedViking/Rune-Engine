#version 450
#include "SceneCommon.glsl"

layout(location = 0) out vec4 fragColor;

// Screen-space GI inputs (set 1): opaque G-buffer, depth and SSAO.
layout(set = 1, binding = 0) uniform sampler2D gbufferNormalRoughness;
layout(set = 1, binding = 1) uniform sampler2D gbufferAlbedoMetallic;
layout(set = 1, binding = 2) uniform sampler2D gbufferOcclusion;
layout(set = 1, binding = 3) uniform sampler2D giDepthTexture;
layout(set = 1, binding = 4) uniform sampler2D giAoTexture;

// Screen-space global illumination and reflections. Runs after the opaque pass
// and writes an additive delta: diffuse inter-reflection gathered by
// screen-space ray marching plus reflection rays that hit geometry, layered on
// top of the split-sum IBL the forward shaders already produced.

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

vec3 LinearizeDisplayColor(vec3 encoded)
{
    return pow(max(encoded, vec3(0.0)), vec3(2.2));
}

float AmbientOcclusionSample(vec2 uv)
{
    vec2 size = vec2(textureSize(giAoTexture, 0));
    vec2 texel = 0.5 / size;
    float ao = texture(giAoTexture, uv + vec2(-texel.x, -texel.y)).r +
        texture(giAoTexture, uv + vec2(texel.x, -texel.y)).r +
        texture(giAoTexture, uv + vec2(-texel.x, texel.y)).r +
        texture(giAoTexture, uv + vec2(texel.x, texel.y)).r;
    return clamp(ao * 0.25, 0.0, 1.0);
}

bool IsBehindSurface(vec3 point, vec2 uv, out vec3 scenePoint)
{
    float sceneDepth = texture(giDepthTexture, clamp(uv, vec2(0.0), vec2(1.0))).r;
    if (sceneDepth >= 0.9999)
    {
        scenePoint = point;
        return false;
    }
    scenePoint = WorldPositionFromDepth(clamp(uv, vec2(0.0), vec2(1.0)), sceneDepth);
    return distance(point, scene.cameraPosition.xyz) > distance(scenePoint, scene.cameraPosition.xyz);
}

// World-space screen ray march: advances along the ray and reports a hit once
// the ray point passes behind the visible surface at its projected pixel.
bool ScreenTrace(vec3 origin, vec3 direction, float maxDistance, float jitter, out vec2 hitUv)
{
    const int STEPS = 24;
    const float stepLength = maxDistance / float(STEPS);
    const float thickness = stepLength * 2.5 + 0.05;
    float previousT = stepLength * jitter;
    float currentT = previousT;
    for (int i = 0; i < STEPS; ++i)
    {
        currentT += stepLength;
        vec3 point = origin + direction * currentT;
        vec4 clip = scene.viewProjection * vec4(point, 1.0);
        if (clip.w <= 0.0001)
            return false;
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
            return false;

        vec3 scenePoint;
        if (IsBehindSurface(point, uv, scenePoint) && distance(point, scenePoint) < thickness)
        {
            // Binary refine the crossing between the previous and current step.
            float lo = previousT;
            float hi = currentT;
            for (int refine = 0; refine < 4; ++refine)
            {
                float mid = (lo + hi) * 0.5;
                vec3 midPoint = origin + direction * mid;
                vec4 midClip = scene.viewProjection * vec4(midPoint, 1.0);
                if (midClip.w <= 0.0001)
                    break;
                vec2 midUv = midClip.xy / midClip.w * 0.5 + 0.5;
                if (any(lessThan(midUv, vec2(0.0))) || any(greaterThan(midUv, vec2(1.0))))
                    break;
                vec3 midScenePoint;
                if (IsBehindSurface(midPoint, midUv, midScenePoint) && distance(midPoint, midScenePoint) < thickness)
                    hi = mid;
                else
                    lo = mid;
            }
            vec3 hitPoint = origin + direction * hi;
            vec4 hitClip = scene.viewProjection * vec4(hitPoint, 1.0);
            if (hitClip.w <= 0.0001)
                return false;
            hitUv = clamp(hitClip.xy / hitClip.w * 0.5 + 0.5, vec2(0.001), vec2(0.999));
            return true;
        }
        previousT = currentT;
    }
    return false;
}

vec3 FresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

void main()
{
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(giDepthTexture, 0));
    float depth = texture(giDepthTexture, uv).r;
    if (depth >= 0.9999)
    {
        fragColor = vec4(0.0);
        return;
    }
    vec4 gbOcclusion = texture(gbufferOcclusion, uv);
    if (gbOcclusion.g > 0.5)
    {
        // Unlit material: GI does not contribute.
        fragColor = vec4(0.0);
        return;
    }

    vec4 gbNormal = texture(gbufferNormalRoughness, uv);
    vec4 gbAlbedo = texture(gbufferAlbedoMetallic, uv);
    vec3 N = normalize(gbNormal.rgb * 2.0 - 1.0);
    float roughness = clamp(gbNormal.a, 0.02, 1.0);
    vec3 albedo = gbAlbedo.rgb;
    float metallic = clamp(gbAlbedo.a, 0.0, 1.0);
    float occlusion = clamp(gbOcclusion.r * AmbientOcclusionSample(uv), 0.0, 1.0);

    vec3 P = WorldPositionFromDepth(uv, depth);
    vec3 V = normalize(scene.cameraPosition.xyz - P);
    float NdotV = max(dot(N, V), 0.0001);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = FresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    float noise = InterleavedGradientNoise(gl_FragCoord.xy);
    float maxDistance = scene.giParams.x;

    // Tangent basis rotated per pixel to spread the sparse kernel.
    vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 basisT = normalize(cross(up, N));
    vec3 basisB = cross(N, basisT);
    float baseAngle = noise * 6.2831853;
    float ca = cos(baseAngle);
    float sa = sin(baseAngle);
    vec3 T = basisT * ca + basisB * sa;
    vec3 B = basisB * ca - basisT * sa;

    // Diffuse GI: cosine-weighted screen-space rays. Misses contribute nothing
    // because the IBL irradiance already supplies the sky / remote ambient term.
    const int DIFFUSE_RAYS = 8;
    vec3 indirect = vec3(0.0);
    for (int i = 0; i < DIFFUSE_RAYS; ++i)
    {
        float t = (float(i) + 0.5) / float(DIFFUSE_RAYS);
        float phi = baseAngle + float(i) * 2.39996323;
        float r = sqrt(t);
        float z = sqrt(max(1.0 - r * r, 0.0));
        vec3 direction = normalize(T * (r * cos(phi)) + B * (r * sin(phi)) + N * z);
        vec2 hitUv;
        if (ScreenTrace(P + N * 0.01, direction, maxDistance, fract(noise + float(i) * 0.37), hitUv))
            indirect += LinearizeDisplayColor(texture(sceneColorTexture, hitUv).rgb);
    }
    indirect /= float(DIFFUSE_RAYS);
    vec3 diffuseDelta = kD * albedo * indirect * occlusion * 0.65;

    // Screen-space reflections: sharp surfaces trace the opaque color buffer and
    // add what the reflection sees; rough surfaces keep the prefiltered IBL.
    vec3 reflectionDelta = vec3(0.0);
    float sharpness = 1.0 - smoothstep(0.25, 0.7, roughness);
    if (sharpness > 0.01)
    {
        vec3 R = reflect(-V, N);
        float coneJitter = roughness * roughness * 0.35;
        vec3 jitterDir = T * ((noise - 0.5) * coneJitter) + B * ((fract(noise * 7.31) - 0.5) * coneJitter);
        R = normalize(R + jitterDir);
        if (dot(R, N) < 0.0)
            R = reflect(-V, N);
        vec2 hitUv;
        if (ScreenTrace(P + N * 0.01, R, maxDistance, noise, hitUv))
        {
            vec3 hitColor = LinearizeDisplayColor(texture(sceneColorTexture, hitUv).rgb);
            vec2 brdf = texture(brdfLut, clamp(vec2(NdotV, roughness), 0.0, 1.0)).rg;
            vec3 envReflection = textureLod(prefilteredMap, R, roughness * scene.environmentParams.y).rgb *
                (F * brdf.x + brdf.y) * scene.environmentParams.z;
            vec3 geometryReflection = hitColor * (F * brdf.x + brdf.y) * scene.environmentParams.z;
            reflectionDelta = max(geometryReflection - envReflection, vec3(0.0)) * sharpness * occlusion;
        }
    }

    // The opaque color target stores display-encoded (gamma 2.2) values, and the
    // composite is added directly onto it. Convert the linear GI delta into the
    // exact display-space difference so energy is conserved and stays clamped.
    vec3 delta = (diffuseDelta + reflectionDelta) * scene.giParams.y;
    vec3 baseDisplay = texture(sceneColorTexture, uv).rgb;
    vec3 baseLinear = LinearizeDisplayColor(baseDisplay);
    vec3 litDisplay = pow(clamp(baseLinear + delta, 0.0, 1.0), vec3(1.0 / 2.2));
    fragColor = vec4(max(litDisplay - baseDisplay, vec3(0.0)), 1.0);
}
