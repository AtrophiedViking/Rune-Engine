#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inTangent;
layout(location = 3) in vec2 inTexCoord;
layout(location = 4) in uvec4 inJoints;
layout(location = 5) in vec4 inWeights;
layout(location = 6) in vec2 inTexCoord1;

layout(std430, set = 2, binding = 0) readonly buffer SkinPalette
{
    mat4 JointMatrices[];
};

layout(push_constant) uniform PushConstants
{
    mat4 model;
    mat4 viewProjection;
} pc;

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec3 outTangent;
layout(location = 2) out vec3 outBitangent;
layout(location = 3) out vec2 outTexCoord;
layout(location = 4) out vec3 outWorldPosition;
layout(location = 5) out vec2 outTexCoord1;

void main()
{
    mat4 skin = mat4(1.0);
    float totalWeight = inWeights.x + inWeights.y + inWeights.z + inWeights.w;
    if (totalWeight > 0.0001)
    {
        skin = JointMatrices[inJoints.x] * inWeights.x
            + JointMatrices[inJoints.y] * inWeights.y
            + JointMatrices[inJoints.z] * inWeights.z
            + JointMatrices[inJoints.w] * inWeights.w;
        skin *= 1.0 / totalWeight;
    }

    mat4 skinModel = pc.model * skin;
    vec4 worldPosition = skinModel * vec4(inPosition, 1.0);
    gl_Position = pc.viewProjection * worldPosition;

    mat3 normalMatrix = mat3(skinModel);
    vec3 normal = normalize(normalMatrix * inNormal);
    vec3 tangent = vec3(0.0);
    vec3 bitangent = vec3(0.0);
    float tangentLength = dot(inTangent.xyz, inTangent.xyz);
    if (tangentLength > 1e-10)
        tangent = normalize(normalMatrix * inTangent.xyz);
    if (dot(tangent, tangent) > 1e-10)
        bitangent = normalize(cross(normal, tangent) * inTangent.w);

    outNormal = normal;
    outTangent = tangent;
    outBitangent = bitangent;
    outTexCoord = inTexCoord;
    outWorldPosition = worldPosition.xyz;
    outTexCoord1 = inTexCoord1;
}
