#version 450

layout(location = 0) out vec4 fragColor;

// Display-space GI delta (RGBA16F): raw GI + G-buffer normal + opaque depth.
layout(set = 0, binding = 0) uniform sampler2D giSourceTexture;
layout(set = 0, binding = 1) uniform sampler2D giNormalTexture;
layout(set = 0, binding = 2) uniform sampler2D giDepthTexture;

// Edge-aware 5x5 gaussian blur: smooths the sparse screen-space ray noise while
// respecting depth and normal discontinuities so light does not bleed across
// object silhouettes.
void main()
{
    vec2 size = vec2(textureSize(giSourceTexture, 0));
    vec2 uv = gl_FragCoord.xy / size;
    vec2 texel = 1.0 / size;

    float centerDepth = texture(giDepthTexture, uv).r;
    if (centerDepth >= 0.9999)
    {
        fragColor = vec4(0.0);
        return;
    }
    vec3 centerNormal = normalize(texture(giNormalTexture, uv).rgb * 2.0 - 1.0);

    vec3 sum = vec3(0.0);
    float weightSum = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            vec2 sampleUv = uv + vec2(float(x), float(y)) * texel;
            float sampleDepth = texture(giDepthTexture, sampleUv).r;
            vec3 sampleNormal = normalize(texture(giNormalTexture, sampleUv).rgb * 2.0 - 1.0);
            float normalWeight = pow(max(dot(centerNormal, sampleNormal), 0.0), 8.0);
            float depthWeight = exp(-abs(sampleDepth - centerDepth) * 2000.0);
            float spatialWeight = exp(-float(x * x + y * y) / 3.0);
            float weight = spatialWeight * normalWeight * depthWeight + 1e-4;
            sum += texture(giSourceTexture, sampleUv).rgb * weight;
            weightSum += weight;
        }
    }
    fragColor = vec4(sum / max(weightSum, 1e-4), 1.0);
}
