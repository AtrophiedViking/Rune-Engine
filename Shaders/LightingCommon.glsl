#ifndef LIGHTING_COMMON_GLSL
#define LIGHTING_COMMON_GLSL

#include "SceneCommon.glsl"

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inTangent;
layout(location = 2) in vec3 inBitangent;
layout(location = 3) in vec2 inTexCoord;
layout(location = 4) in vec3 inWorldPosition;
layout(location = 5) in vec2 inTexCoord1;

// Material texture slots; the binding numbers match MaterialTextureSlot in AssetTypes.h
// and the textureFlags bits in MaterialUniforms.
layout(set = 1, binding = 0) uniform sampler2D baseColorTexture;
layout(set = 1, binding = 1) uniform sampler2D metallicRoughnessTexture;
layout(set = 1, binding = 2) uniform sampler2D normalTexture;
layout(set = 1, binding = 4) uniform sampler2D emissiveTexture;
layout(set = 1, binding = 5) uniform sampler2D occlusionTexture;
layout(set = 1, binding = 6) uniform sampler2D specularTexture;
layout(set = 1, binding = 7) uniform sampler2D specularColorTexture;
layout(set = 1, binding = 8) uniform sampler2D clearcoatTexture;
layout(set = 1, binding = 9) uniform sampler2D clearcoatRoughnessTexture;
layout(set = 1, binding = 10) uniform sampler2D clearcoatNormalTexture;
layout(set = 1, binding = 11) uniform sampler2D sheenColorTexture;
layout(set = 1, binding = 12) uniform sampler2D sheenRoughnessTexture;
layout(set = 1, binding = 13) uniform sampler2D anisotropyTexture;
layout(set = 1, binding = 14) uniform sampler2D transmissionTexture;
layout(set = 1, binding = 15) uniform sampler2D thicknessTexture;
layout(set = 1, binding = 16) uniform sampler2D diffuseTransmissionTexture;
layout(set = 1, binding = 17) uniform sampler2D diffuseTransmissionColorTexture;
layout(set = 1, binding = 18) uniform sampler2D iridescenceTexture;
layout(set = 1, binding = 19) uniform sampler2D iridescenceThicknessTexture;

// Layout mirrors MaterialUniforms in LightingPipeline.h (std140, 784 bytes).
layout(set = 1, binding = 3) uniform MaterialUniforms
{
    vec4 baseColorFactor;
    vec4 specularColorFactor;        // rgb: specular color, w: specular factor
    vec4 sheenColorFactor;           // rgb: sheen color, w: sheen roughness
    vec4 attenuationColor;           // rgb: volume attenuation color, w: attenuation distance (0 = none)
    vec4 emissiveFactor;             // rgb: emissive factor * strength, w: occlusion strength
    vec4 iridescenceParams;          // x: factor, y: ior, z: thickness min (nm), w: thickness max (nm)
    vec4 diffuseTransmissionColor;   // rgb: diffuse transmission color, w: diffuse transmission factor
    float metallicFactor;
    float roughnessFactor;
    float clearcoatFactor;
    float clearcoatRoughness;
    float anisotropyFactor;
    float anisotropyRotation;
    float transmissionFactor;
    float ior;
    float thicknessFactor;
    float dispersion;
    float normalScale;
    float alphaCutoff;
    int textureFlags;
    int alphaMode;
    int unlit;
    int padding;
    vec4 textureUv[19];              // offset.xy, scale.xy
    vec4 textureUvParams[19];        // x: rotation (radians), y: TEXCOORD set
} material;

const int ALPHA_MODE_OPAQUE = 0;
const int ALPHA_MODE_MASK = 1;
const int ALPHA_MODE_BLEND = 2;

// Opaque-pass MRT outputs feeding the screen-space GI pass. Transparent
// pipelines are compiled with TRANSPARENT_PASS and depth-only pipelines with
// DEPTH_ONLY_PASS; both omit these outputs.
#if !defined(TRANSPARENT_PASS) && !defined(DEPTH_ONLY_PASS)
layout(location = 1) out vec4 gbufferNormalRoughness;
layout(location = 2) out vec4 gbufferAlbedoMetallic;
layout(location = 3) out vec4 gbufferOcclusion;
#endif

const int SLOT_BASE_COLOR = 0;
const int SLOT_METALLIC_ROUGHNESS = 1;
const int SLOT_NORMAL = 2;
const int SLOT_EMISSIVE = 3;
const int SLOT_OCCLUSION = 4;
const int SLOT_SPECULAR = 5;
const int SLOT_SPECULAR_COLOR = 6;
const int SLOT_CLEARCOAT = 7;
const int SLOT_CLEARCOAT_ROUGHNESS = 8;
const int SLOT_CLEARCOAT_NORMAL = 9;
const int SLOT_SHEEN_COLOR = 10;
const int SLOT_SHEEN_ROUGHNESS = 11;
const int SLOT_ANISOTROPY = 12;
const int SLOT_TRANSMISSION = 13;
const int SLOT_THICKNESS = 14;
const int SLOT_DIFFUSE_TRANSMISSION = 15;
const int SLOT_DIFFUSE_TRANSMISSION_COLOR = 16;
const int SLOT_IRIDESCENCE = 17;
const int SLOT_IRIDESCENCE_THICKNESS = 18;

struct Surface
{
    vec3 normal;
    vec3 clearcoatNormal;
    vec3 baseColor;
    float alpha;
    float metallic;
    float roughness;
    vec3 worldPosition;
    vec3 emissive;
    float occlusion;
    vec3 specularColor;
    float specularFactor;
    float clearcoatFactor;
    float clearcoatRoughness;
    vec3 sheenColor;
    float sheenRoughness;
    float anisotropy;
    float anisotropyRotation;
    float transmission;
    float thickness;
    vec3 diffuseTransmissionColor;
    float diffuseTransmission;
    float ior;
    float dispersion;
    float iridescenceFactor;
    float iridescenceIor;
    float iridescenceThicknessMin;
    float iridescenceThicknessMax;
    float iridescenceThicknessSample;
};

bool MaterialHasTexture(int slot)
{
    return (material.textureFlags & (1 << slot)) != 0;
}

// KHR_texture_transform: uv' = translation * rotation * scale * uv, applied to
// the TEXCOORD set selected by the texture info (0 -> TEXCOORD_0, 1 -> TEXCOORD_1).
vec2 MaterialUvGet(int slot)
{
    vec2 uv = material.textureUvParams[slot].y > 0.5 ? inTexCoord1 : inTexCoord;
    vec2 scaled = uv * material.textureUv[slot].zw;
    float rotation = material.textureUvParams[slot].x;
    float c = cos(rotation);
    float s = sin(rotation);
    return vec2(c * scaled.x - s * scaled.y, s * scaled.x + c * scaled.y) + material.textureUv[slot].xy;
}

// Builds an orthonormal tangent basis for normal mapping. Vertex tangents are
// used when present; derivative and orthonormal fallbacks keep meshes without
// authored tangents free of degenerate basis vectors.
void NormalBasisGet(vec3 geometricNormal, vec2 uv, out vec3 tangent, out vec3 bitangent)
{
    tangent = inTangent;
    bitangent = inBitangent;
    if (dot(tangent, tangent) < 1e-10 || dot(bitangent, bitangent) < 1e-10)
    {
        vec3 dp1 = dFdx(inWorldPosition);
        vec3 dp2 = dFdy(inWorldPosition);
        vec2 duv1 = dFdx(uv);
        vec2 duv2 = dFdy(uv);
        float det = duv1.x * duv2.y - duv2.x * duv1.y;
        if (abs(det) > 1e-12)
        {
            tangent = (dp1 * duv2.y - dp2 * duv1.y) / det;
            bitangent = (dp2 * duv1.x - dp1 * duv2.x) / det;
        }
        else
        {
            vec3 helper = abs(geometricNormal.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
            tangent = normalize(cross(helper, geometricNormal));
            bitangent = cross(geometricNormal, tangent);
        }
    }

    tangent -= geometricNormal * dot(geometricNormal, tangent);
    float tangentLength = dot(tangent, tangent);
    if (tangentLength < 1e-10)
    {
        vec3 helper = abs(geometricNormal.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        tangent = normalize(cross(helper, geometricNormal));
        bitangent = cross(geometricNormal, tangent);
        return;
    }
    tangent /= sqrt(tangentLength);
    float handedness = dot(cross(geometricNormal, tangent), bitangent) < 0.0 ? -1.0 : 1.0;
    bitangent = cross(geometricNormal, tangent) * handedness;
}

Surface SurfaceGet()
{
    // Double-sided materials render both winding orders; flip the geometric normal
    // for back-facing fragments so the BSDF evaluates on the visible side.
    vec3 geometricNormal = normalize(inNormal);
    if (!gl_FrontFacing)
        geometricNormal = -geometricNormal;

    vec3 normal = geometricNormal;
    if (MaterialHasTexture(SLOT_NORMAL))
    {
        vec2 normalUv = MaterialUvGet(SLOT_NORMAL);
        vec3 sampledNormal = texture(normalTexture, normalUv).xyz * 2.0 - 1.0;
        sampledNormal.xy *= material.normalScale;
        vec3 tangent;
        vec3 bitangent;
        NormalBasisGet(geometricNormal, normalUv, tangent, bitangent);
        normal = normalize(tangent * sampledNormal.x + bitangent * sampledNormal.y + geometricNormal * sampledNormal.z);
    }

    vec3 clearcoatNormal = geometricNormal;
    if (MaterialHasTexture(SLOT_CLEARCOAT_NORMAL))
    {
        vec2 clearcoatUv = MaterialUvGet(SLOT_CLEARCOAT_NORMAL);
        vec3 sampledNormal = texture(clearcoatNormalTexture, clearcoatUv).xyz * 2.0 - 1.0;
        vec3 tangent;
        vec3 bitangent;
        NormalBasisGet(geometricNormal, clearcoatUv, tangent, bitangent);
        clearcoatNormal = normalize(tangent * sampledNormal.x + bitangent * sampledNormal.y + geometricNormal * sampledNormal.z);
    }

    vec4 baseColor = material.baseColorFactor;
    if (MaterialHasTexture(SLOT_BASE_COLOR))
        baseColor *= texture(baseColorTexture, MaterialUvGet(SLOT_BASE_COLOR));

    float metallic = material.metallicFactor;
    float roughness = material.roughnessFactor;
    if (MaterialHasTexture(SLOT_METALLIC_ROUGHNESS))
    {
        vec4 packed = texture(metallicRoughnessTexture, MaterialUvGet(SLOT_METALLIC_ROUGHNESS));
        roughness *= packed.g;
        metallic *= packed.b;
    }

    vec3 emissive = material.emissiveFactor.rgb;
    if (MaterialHasTexture(SLOT_EMISSIVE))
        emissive *= texture(emissiveTexture, MaterialUvGet(SLOT_EMISSIVE)).rgb;

    float occlusion = 1.0;
    if (MaterialHasTexture(SLOT_OCCLUSION))
        occlusion = mix(1.0, texture(occlusionTexture, MaterialUvGet(SLOT_OCCLUSION)).r, material.emissiveFactor.w);

    vec3 specularColor = material.specularColorFactor.rgb;
    float specularFactor = material.specularColorFactor.w;
    if (MaterialHasTexture(SLOT_SPECULAR))
        specularFactor *= texture(specularTexture, MaterialUvGet(SLOT_SPECULAR)).a;
    if (MaterialHasTexture(SLOT_SPECULAR_COLOR))
        specularColor *= texture(specularColorTexture, MaterialUvGet(SLOT_SPECULAR_COLOR)).rgb;

    float clearcoatFactor = material.clearcoatFactor;
    float clearcoatRoughness = material.clearcoatRoughness;
    if (MaterialHasTexture(SLOT_CLEARCOAT))
        clearcoatFactor *= texture(clearcoatTexture, MaterialUvGet(SLOT_CLEARCOAT)).r;
    if (MaterialHasTexture(SLOT_CLEARCOAT_ROUGHNESS))
        clearcoatRoughness *= texture(clearcoatRoughnessTexture, MaterialUvGet(SLOT_CLEARCOAT_ROUGHNESS)).g;

    vec3 sheenColor = material.sheenColorFactor.rgb;
    float sheenRoughness = material.sheenColorFactor.w;
    if (MaterialHasTexture(SLOT_SHEEN_COLOR))
        sheenColor *= texture(sheenColorTexture, MaterialUvGet(SLOT_SHEEN_COLOR)).rgb;
    if (MaterialHasTexture(SLOT_SHEEN_ROUGHNESS))
        sheenRoughness *= texture(sheenRoughnessTexture, MaterialUvGet(SLOT_SHEEN_ROUGHNESS)).a;

    float anisotropy = material.anisotropyFactor;
    float anisotropyRotation = material.anisotropyRotation;
    if (MaterialHasTexture(SLOT_ANISOTROPY))
    {
        vec3 packed = texture(anisotropyTexture, MaterialUvGet(SLOT_ANISOTROPY)).rgb;
        vec2 direction = packed.rg * 2.0 - 1.0;
        anisotropy *= packed.b;
        anisotropyRotation += atan(direction.y, direction.x);
    }

    float transmission = material.transmissionFactor;
    if (MaterialHasTexture(SLOT_TRANSMISSION))
        transmission *= texture(transmissionTexture, MaterialUvGet(SLOT_TRANSMISSION)).r;

    float thickness = material.thicknessFactor;
    if (MaterialHasTexture(SLOT_THICKNESS))
        thickness *= texture(thicknessTexture, MaterialUvGet(SLOT_THICKNESS)).g;

    vec3 diffuseTransmissionColor = material.diffuseTransmissionColor.rgb;
    float diffuseTransmission = material.diffuseTransmissionColor.w;
    if (MaterialHasTexture(SLOT_DIFFUSE_TRANSMISSION))
        diffuseTransmission *= texture(diffuseTransmissionTexture, MaterialUvGet(SLOT_DIFFUSE_TRANSMISSION)).r;
    if (MaterialHasTexture(SLOT_DIFFUSE_TRANSMISSION_COLOR))
        diffuseTransmissionColor *= texture(diffuseTransmissionColorTexture, MaterialUvGet(SLOT_DIFFUSE_TRANSMISSION_COLOR)).rgb;

    float iridescenceFactor = material.iridescenceParams.x;
    float iridescenceThicknessSample = 0.0;
    if (MaterialHasTexture(SLOT_IRIDESCENCE))
        iridescenceFactor *= texture(iridescenceTexture, MaterialUvGet(SLOT_IRIDESCENCE)).r;
    if (MaterialHasTexture(SLOT_IRIDESCENCE_THICKNESS))
        iridescenceThicknessSample = texture(iridescenceThicknessTexture, MaterialUvGet(SLOT_IRIDESCENCE_THICKNESS)).g;

    Surface surface;
    surface.normal = normal;
    surface.clearcoatNormal = clearcoatNormal;
    surface.baseColor = baseColor.rgb;
    surface.alpha = baseColor.a;
    surface.metallic = clamp(metallic, 0.0, 1.0);
    surface.roughness = clamp(roughness, 0.0, 1.0);
    surface.worldPosition = inWorldPosition;
    surface.emissive = emissive;
    surface.occlusion = occlusion;
    surface.specularColor = specularColor;
    surface.specularFactor = specularFactor;
    surface.clearcoatFactor = clearcoatFactor;
    surface.clearcoatRoughness = clearcoatRoughness;
    surface.sheenColor = sheenColor;
    surface.sheenRoughness = sheenRoughness;
    surface.anisotropy = anisotropy;
    surface.anisotropyRotation = anisotropyRotation;
    surface.transmission = transmission;
    surface.thickness = thickness;
    surface.diffuseTransmissionColor = diffuseTransmissionColor;
    surface.diffuseTransmission = diffuseTransmission;
    surface.ior = material.ior;
    surface.dispersion = material.dispersion;
    surface.iridescenceFactor = iridescenceFactor;
    surface.iridescenceIor = material.iridescenceParams.y;
    surface.iridescenceThicknessMin = material.iridescenceParams.z;
    surface.iridescenceThicknessMax = material.iridescenceParams.w;
    surface.iridescenceThicknessSample = iridescenceThicknessSample;
    return surface;
}

bool SurfaceAlphaDiscard(Surface surface)
{
    return material.alphaMode == ALPHA_MODE_MASK && surface.alpha < material.alphaCutoff;
}

// Packs the surface into the G-buffer consumed by the screen-space GI pass:
// target 1 = world normal + roughness, target 2 = base color + metallic,
// target 3 = baked occlusion + unlit flag.
void GbufferWrite(Surface surface)
{
#if !defined(TRANSPARENT_PASS) && !defined(DEPTH_ONLY_PASS)
    gbufferNormalRoughness = vec4(normalize(surface.normal) * 0.5 + 0.5, clamp(surface.roughness, 0.02, 1.0));
    gbufferAlbedoMetallic = vec4(clamp(surface.baseColor, 0.0, 1.0), clamp(surface.metallic, 0.0, 1.0));
    gbufferOcclusion = vec4(clamp(surface.occlusion, 0.0, 1.0), material.unlit != 0 ? 1.0 : 0.0, 0.0, 1.0);
#endif
}

// Blend pipelines consume the fragment alpha; opaque and masked pipelines write
// an opaque alpha value so the render target stays fully covered.
float SurfaceOutputAlphaGet(Surface surface)
{
    return material.alphaMode == ALPHA_MODE_BLEND ? clamp(surface.alpha, 0.0, 1.0) : 1.0;
}

// 3x3 PCF directional shadow lookup for the primary light (index 0).
float ShadowFactorGet(vec3 worldPosition, vec3 normal, vec3 lightDirection)
{
    if (scene.shadowParams.x < 0.5)
        return 1.0;
    float texel = scene.shadowParams.w;
    if (texel <= 0.0)
        return 1.0;

    vec3 offsetPosition = worldPosition + normal * scene.shadowParams.z;
    vec4 clip = scene.shadowViewProjection * vec4(offsetPosition, 1.0);
    if (clip.w <= 0.0)
        return 1.0;
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    if (ndc.z <= 0.0 || ndc.z >= 1.0 ||
        any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
        return 1.0;

    float slopeBias = (1.0 - max(dot(normal, lightDirection), 0.0)) * 0.0015;
    float bias = scene.shadowParams.y + slopeBias;
    float lit = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            float depth = texture(shadowMap, uv + vec2(x, y) * texel).r;
            lit += (ndc.z - bias <= depth) ? 1.0 : 0.0;
        }
    }
    return lit / 9.0;
}

// Split-sum image-based lighting lookups.
vec3 IrradianceGet(vec3 normal)
{
    return texture(irradianceMap, normal).rgb;
}

vec3 PrefilteredRadianceGet(vec3 reflection, float roughness)
{
    return textureLod(prefilteredMap, reflection, roughness * scene.environmentParams.y).rgb;
}

vec2 BrdfLutGet(float NdotV, float roughness)
{
    return texture(brdfLut, clamp(vec2(NdotV, roughness), 0.0, 1.0)).rg;
}

// Screen-space ambient occlusion at the current fragment. A 4-tap box over the
// per-pixel kernel noise smooths the result before it attenuates ambient light.
float AmbientOcclusionGet()
{
    if (scene.aoParams.x < 0.5)
        return 1.0;
    vec2 size = vec2(textureSize(aoTexture, 0));
    vec2 uv = gl_FragCoord.xy / size;
    vec2 texel = 0.5 / size;
    float ao = texture(aoTexture, uv + vec2(-texel.x, -texel.y)).r +
        texture(aoTexture, uv + vec2(texel.x, -texel.y)).r +
        texture(aoTexture, uv + vec2(-texel.x, texel.y)).r +
        texture(aoTexture, uv + vec2(texel.x, texel.y)).r;
    return clamp(ao * 0.25, 0.0, 1.0);
}

#endif
