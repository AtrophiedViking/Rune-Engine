#version 450
#include "LightingCommon.glsl"

layout(location = 0) out vec4 fragColor;

// Disney principled BSDF (Burley 2012 + 2015 extensions) with anisotropic GGX specular,
// clearcoat, sheen, subsurface diffuse, iridescence, dispersion, and dielectric
// transmission/refraction.

float DistributionGGX(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom);
}

float AnisotropicGGXDistribution(float NdotH, float TdotH, float BdotH, float ax, float ay)
{
    float d = (TdotH * TdotH) / (ax * ax) + (BdotH * BdotH) / (ay * ay) + NdotH * NdotH;
    return 1.0 / (PI * ax * ay * d * d);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(float NdotV, float NdotL, float roughness)
{
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 FresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float DisneyDiffuseFactor(float NdotL, float NdotV, float LdotH, float roughness)
{
    float fD90 = 0.5 + 2.0 * roughness * LdotH * LdotH;
    float fDL = 1.0 + (fD90 - 1.0) * pow(1.0 - NdotL, 5.0);
    float fDV = 1.0 + (fD90 - 1.0) * pow(1.0 - NdotV, 5.0);
    return fDL * fDV / PI;
}

float DisneySubsurfaceFactor(float NdotL, float NdotV, float LdotH, float roughness)
{
    float fss90 = roughness * LdotH * LdotH;
    float fss = mix(1.0, fss90, pow(1.0 - NdotL, 5.0)) * mix(1.0, fss90, pow(1.0 - NdotV, 5.0));
    return 1.25 * (fss * (1.0 / (NdotL + NdotV + 0.0001) - 0.5) + 0.5);
}

vec2 ClipToUv(vec4 clip)
{
    return clip.w > 0.0001
        ? (clip.xy / clip.w) * 0.5 + 0.5
        : vec2(0.5);
}

vec3 BackgroundSampleGet(vec3 refracted, float thickness, vec3 surfacePosition)
{
    vec3 samplePosition = surfacePosition + refracted * thickness;
    vec2 uv = ClipToUv(scene.viewProjection * vec4(samplePosition, 1.0));
    vec3 encoded = texture(sceneColorTexture, clamp(uv, vec2(0.002), vec2(0.998))).rgb;
    return pow(max(encoded, vec3(0.0)), vec3(2.2));
}

void main()
{
    Surface surface = SurfaceGet();
    if (SurfaceAlphaDiscard(surface))
        discard;
    GbufferWrite(surface);
    if (material.unlit != 0)
    {
        fragColor = DisplayColorGet(surface.baseColor, SurfaceOutputAlphaGet(surface));
        return;
    }

    vec3 N = normalize(surface.normal);
    vec3 V = normalize(scene.cameraPosition.xyz - surface.worldPosition);
    float NdotV = max(dot(N, V), 0.0001);

    vec3 albedo = surface.baseColor;
    float metallic = clamp(surface.metallic, 0.0, 1.0);
    float roughness = clamp(surface.roughness, 0.02, 1.0);

    float specular = clamp(surface.specularFactor, 0.0, 1.0);
    vec3 specularColor = clamp(surface.specularColor, 0.0, 1.0);
    float anisotropy = clamp(surface.anisotropy, 0.0, 1.0);
    vec3 sheenColor = clamp(surface.sheenColor, 0.0, 1.0);
    float sheenRoughness = clamp(surface.sheenRoughness, 0.05, 1.0);
    float clearcoat = clamp(surface.clearcoatFactor, 0.0, 1.0);
    float clearcoatRoughness = clamp(surface.clearcoatRoughness, 0.04, 1.0);
    float subsurface = clamp(surface.diffuseTransmission, 0.0, 1.0);
    vec3 subsurfaceColor = clamp(surface.diffuseTransmissionColor, 0.0, 1.0);
    float transmission = clamp(surface.transmission, 0.0, 1.0);
    float ior = clamp(surface.ior, 1.0, 3.0);
    float thickness = max(surface.thickness, 0.0);
    float attenuationDistance = max(material.attenuationColor.w, 0.0);
    vec3 attenuationColor = clamp(material.attenuationColor.rgb, 0.0001, 1.0);

    // Dielectric F0 from KHR_materials_specular (0.04 at default factor 1.0).
    vec3 F0 = mix(0.04 * specular * specularColor, albedo, metallic);

    // KHR_materials_iridescence: thin-film interference tints the specular Fresnel.
    // Optical path difference 2 * n * d * cos(theta_t) with Snell refraction into
    // the film; constructive wavelengths get 0.5 + 0.5 * cos(2 * pi * opd / lambda).
    vec3 iridescenceTint = vec3(1.0);
    float iridescence = clamp(surface.iridescenceFactor, 0.0, 1.0);
    if (iridescence > 0.0)
    {
        float filmIor = clamp(surface.iridescenceIor, 1.0, 2.333);
        float filmThickness = mix(surface.iridescenceThicknessMin, surface.iridescenceThicknessMax,
            clamp(surface.iridescenceThicknessSample, 0.0, 1.0));
        float sinThetaI2 = 1.0 - NdotV * NdotV;
        float cosThetaT = sqrt(max(1.0 - sinThetaI2 / (filmIor * filmIor), 0.0));
        float opd = 2.0 * filmIor * filmThickness * cosThetaT;
        const vec3 Wavelengths = vec3(680.0, 550.0, 440.0); // R, G, B in nanometres
        vec3 interference = 0.5 + 0.5 * cos(2.0 * PI * opd / Wavelengths);
        iridescenceTint = mix(vec3(1.0), 2.0 * interference, iridescence);
    }

    // Anisotropic tangent frame. Fall back to an arbitrary orthogonal basis when
    // the mesh has no valid tangents.
    vec3 fallbackAxis = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = inTangent - N * dot(inTangent, N);
    float tlen = length(T);
    T = tlen > 0.0001 ? T / tlen : normalize(cross(fallbackAxis, N));
    vec3 B = normalize(cross(N, T));
    float anisotropyRotation = surface.anisotropyRotation;
    float cosRot = cos(anisotropyRotation);
    float sinRot = sin(anisotropyRotation);
    vec3 anisoT = cosRot * T + sinRot * B;
    vec3 anisoB = -sinRot * T + cosRot * B;

    float alpha = roughness * roughness;
    float aspect = sqrt(1.0 - 0.9 * anisotropy);
    float ax = max(alpha / aspect, 0.001);
    float ay = max(alpha * aspect, 0.001);

    vec3 Nc = normalize(surface.clearcoatNormal);
    float NcDotV = max(dot(Nc, V), 0.0001);

    float diffuseWeight = (1.0 - metallic) * (1.0 - transmission);
    vec3 Lo = vec3(0.0);

    for (int i = 0; i < scene.lightCount.x; ++i)
    {
        if (i >= 8)
            break;

        vec3 L;
        vec3 lightColor;
        float intensity;
        LightGet(i, L, lightColor, intensity);

        float NdotL = max(dot(N, L), 0.0);
        if (NdotL <= 0.0)
            continue;

        vec3 H = normalize(V + L);
        float NdotH = max(dot(N, H), 0.0);
        float LdotH = max(dot(L, H), 0.0);
        float HdotV = max(dot(H, V), 0.0);

        float TdotH = dot(anisoT, H);
        float BdotH = dot(anisoB, H);
        float D = AnisotropicGGXDistribution(NdotH, TdotH, BdotH, ax, ay);
        float G = GeometrySmith(NdotV, NdotL, roughness);
        vec3 F = FresnelSchlick(HdotV, F0) * iridescenceTint;
        vec3 specularLobe = (D * G * F) / max(4.0 * NdotV * NdotL, 0.0001);

        float fDiffuse = DisneyDiffuseFactor(NdotL, NdotV, LdotH, roughness);
        float fSubsurface = DisneySubsurfaceFactor(NdotL, NdotV, LdotH, roughness);
        vec3 subsurfaceLobe = mix(vec3(1.0), subsurfaceColor, subsurface);
        vec3 diffuseLobe = albedo * mix(fDiffuse, fSubsurface, subsurface) * diffuseWeight * subsurfaceLobe;

        // Disney sheen: grazing-angle retroreflection tinted by sheenColor.
        vec3 sheenLobe = sheenColor * pow(1.0 - LdotH, 5.0) * (1.0 - 0.5 * sheenRoughness);

        vec3 coatAttenuation = vec3(1.0);
        vec3 coatLobe = vec3(0.0);
        if (clearcoat > 0.0)
        {
            float NcDotL = max(dot(Nc, L), 0.0);
            float NcDotH = max(dot(Nc, H), 0.0);
            if (NcDotL > 0.0)
            {
                float Dc = DistributionGGX(NcDotH, clearcoatRoughness);
                float Gc = GeometrySmith(NcDotV, NcDotL, clearcoatRoughness);
                float Fc = 0.04 + 0.96 * pow(1.0 - HdotV, 5.0);
                coatAttenuation = vec3(1.0 - clearcoat * Fc);
                coatLobe = vec3(clearcoat * Dc * Gc * Fc / max(4.0 * NcDotV * NcDotL, 0.0001));
            }
        }

        vec3 radiance = lightColor * intensity;
        float shadow = (i == 0) ? ShadowFactorGet(surface.worldPosition, N, L) : 1.0;
        vec3 brdf = (specularLobe + diffuseLobe) * coatAttenuation + coatLobe + sheenLobe;
        Lo += brdf * radiance * NdotL * shadow;
    }

    const float ao = AmbientOcclusionGet();
    vec3 ambient;
    if (scene.environmentParams.x > 0.5)
    {
        // Split-sum IBL: hemispherical irradiance drives the diffuse lobe and the
        // GGX-prefiltered environment with the BRDF LUT drives the specular lobe.
        vec3 Fambient = FresnelSchlickRoughness(NdotV, F0, roughness) * iridescenceTint;
        vec3 kDambient = (vec3(1.0) - Fambient) * diffuseWeight;
        vec3 irradiance = IrradianceGet(N);
        vec3 subsurfaceLobe = mix(vec3(1.0), subsurfaceColor, subsurface);
        vec3 diffuseIBL = irradiance * (1.0 / PI) * albedo * (1.0 + 0.5 * subsurface) * subsurfaceLobe;
        vec3 reflection = reflect(-V, N);
        vec3 prefiltered = PrefilteredRadianceGet(reflection, roughness);
        vec2 brdf = BrdfLutGet(NdotV, roughness);
        vec3 specularIBL = prefiltered * (Fambient * brdf.x + brdf.y);
        ambient = (kDambient * diffuseIBL + specularIBL) * surface.occlusion * ao * scene.environmentParams.z;
    }
    else
    {
        vec3 Fambient = FresnelSchlickRoughness(NdotV, F0, roughness) * iridescenceTint;
        vec3 kDambient = (vec3(1.0) - Fambient) * diffuseWeight;
        ambient = AmbientRadianceGet() * surface.occlusion * ao *
            (kDambient * albedo * (1.0 + 0.5 * subsurface) +
             Fambient * mix(vec3(0.05), vec3(1.0), 1.0 - roughness));
    }

    vec3 color = ambient + Lo + surface.emissive;

    if (transmission > 0.0)
    {
        // Refract the opaque scene color snapshot through the surface.
        vec3 incident = -V;
        vec3 transmittance = vec3(1.0);
        if (thickness > 0.0 && attenuationDistance > 0.0)
            transmittance = pow(attenuationColor, vec3(thickness / attenuationDistance));

        vec3 transmitted = vec3(0.0);
        if (surface.dispersion > 0.0001)
        {
            // KHR_materials_dispersion: Cauchy n(lambda) = A + B / lambda^2 around the
            // d-line (587.6 nm). The Abbe number Vd = 20 / dispersion fixes nF - nC
            // (486.1 nm vs 656.3 nm), so red, green and blue refract at different IORs.
            float abbe = 20.0 / surface.dispersion;
            float invLambdaF2 = 1.0 / (0.4861 * 0.4861);
            float invLambdaC2 = 1.0 / (0.6563 * 0.6563);
            float invLambdaD2 = 1.0 / (0.5876 * 0.5876);
            float dispersionB = (ior - 1.0) / (abbe * (invLambdaF2 - invLambdaC2));
            float dispersionA = ior - dispersionB * invLambdaD2;
            vec3 iors = vec3(
                dispersionA + dispersionB * invLambdaC2, // red
                ior,                                     // green
                dispersionA + dispersionB * invLambdaF2  // blue
            );
            for (int channel = 0; channel < 3; ++channel)
            {
                vec3 refracted = refract(incident, N, 1.0 / iors[channel]);
                if (dot(refracted, refracted) < 0.0001)
                    refracted = incident; // total internal reflection fallback: straight through
                transmitted[channel] = BackgroundSampleGet(refracted, thickness, surface.worldPosition)[channel];
            }
        }
        else
        {
            vec3 refracted = refract(incident, N, 1.0 / ior);
            if (dot(refracted, refracted) < 0.0001)
                refracted = incident; // total internal reflection fallback: straight through
            // Thin-walled (thickness == 0) transmits without parallax; thick-walled
            // offsets the lookup along the refracted ray.
            transmitted = BackgroundSampleGet(refracted, thickness, surface.worldPosition);
        }

        transmitted *= albedo * transmittance;
        vec3 Fview = FresnelSchlick(NdotV, F0) * iridescenceTint;
        float fresnelAverage = dot(Fview, vec3(0.2126, 0.7152, 0.0722));
        color += transmitted * transmission * (1.0 - fresnelAverage);
    }

    fragColor = DisplayColorGet(color, SurfaceOutputAlphaGet(surface));
}
