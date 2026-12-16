#version 450

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 position;

layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

layout(binding = 1) uniform UniformBuffer {
    vec4 baseColor;
    uint hasTexture;
} ubo;

layout(set = 1, binding = 1) uniform Lighting {
    vec4 cameraAmbient;
    vec4 sunDirection;
    vec4 sunRadiance;
} light;

const float PI = 3.14159265358979323846264338327950288;
const float INV_PI = 0.31831015504887652430775499030746;

void main() {
    // Materialfarbe
    vec4 base = ubo.baseColor;

    if (ubo.hasTexture != 0) {
        base *= texture(texSampler, fragUv);
    }

    // Richtungsvektoren
    vec3 n = normalize(normal);
    vec3 v = normalize(light.cameraAmbient.xyz - position);
    vec3 l = -light.sunDirection.xyz;

    vec3 ambient = light.cameraAmbient.w * base.rgb;

    float diffuse = max(dot(n, l), 0.0);

    float specular = 0.0;

    if (diffuse > 0.0) {
        vec3 h = normalize(l + v);
        specular = pow(max(dot(n, h), 0.0), 100.0);
    }

    outColor = vec4(
            ambient + light.sunRadiance.rgb * (base.rgb * diffuse + specular), base.a
    );
}