#version 450
#include "LightingCommon.glsl"

layout(location = 0) out vec4 fragColor;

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
    vec3 viewDirection = normalize(scene.cameraPosition.xyz - surface.worldPosition);
    float roughness = clamp(surface.roughness, 0.02, 1.0);

    const float ao = AmbientOcclusionGet();
    vec3 color;
    if (scene.environmentParams.x > 0.5)
        color = IrradianceGet(N) * (1.0 / PI) * surface.baseColor * surface.occlusion * ao * scene.environmentParams.z;
    else
        color = AmbientRadianceGet() * surface.baseColor * surface.occlusion * ao;

    for (int i = 0; i < scene.lightCount.x; ++i)
    {
        if (i >= 8)
            break;

        vec3 lightDirection;
        vec3 lightColor;
        float intensity;
        LightGet(i, lightDirection, lightColor, intensity);

        float diffuse = max(dot(N, lightDirection), 0.0);
        float shadow = (i == 0) ? ShadowFactorGet(surface.worldPosition, N, lightDirection) : 1.0;
        color += surface.baseColor * lightColor * intensity * diffuse * shadow;

        vec3 halfVector = normalize(lightDirection + viewDirection);
        float shininess = mix(8.0, 128.0, 1.0 - roughness);
        float specular = pow(max(dot(N, halfVector), 0.0), shininess) * surface.metallic * 0.25;
        color += lightColor * intensity * specular * shadow;
    }

    color += surface.emissive;
    fragColor = DisplayColorGet(color, SurfaceOutputAlphaGet(surface));
}
