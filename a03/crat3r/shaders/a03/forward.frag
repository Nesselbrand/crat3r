#version 450

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 position;

layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

layout(set = 0, binding = 1) uniform UniformBuffer {
    vec4 baseColor;
    uint hasTexture;

    float metallic;
    float roughness;
} ubo;

layout(set = 1, binding = 1) uniform Lighting {
    vec4 cameraAmbient;
    vec4 sunDirection;
    vec4 sunRadiance;
} light;

const float PI = 3.14159265358979323846264338327950288;
const float INV_PI = 0.31831015504887652430775499030746;

float schlickGGX(float cosine, float k) {
    return cosine / (cosine * (1.0 - k) + k);
}

vec3 evaluateLight(vec3 n, vec3 v, vec3 l, vec3 albedo) {
    float nl = dot(n, l);
    float nv = dot(n, v);

    if (nl <= 0.0 || nv <= 0.0) {
        return vec3(0.0);
    }

    vec3 halfVector = normalize(l + v);

    float nh = clamp(dot(n, halfVector), 0.0, 1.0);
    float vh = clamp(dot(v, halfVector), 0.0, 1.0);

    float r = clamp(ubo.roughness, 0.045, 1.0); //Min Roughness > 0 => dann keine extrem hohe Helligkeitswerte

    // Normal Distribution Function (GGX)
    float a2 = r * r * r * r;
    float d = (1.0 - nh * nh) + nh * nh * a2;
    float distribution = a2 / (PI * d * d);

    // Geometry Function (Smith mit Schlick-GGX)
    float k = (r + 1.0) * (r + 1.0) / 8.0;

    float geometry = schlickGGX(nl, k) * schlickGGX(nv, k);

    // Fresnel (Schlick)
    vec3 f0 = mix(vec3(0.04), albedo, ubo.metallic);

    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);

    // Specular
    vec3 specular = distribution * geometry * fresnel / max(4.0 * nl * nv, 0.00001); //max verhindert div durch 0

    // Diffuse
    vec3 diffuse = (1.0 - fresnel) * (1.0 - ubo.metallic) * albedo * INV_PI;

    return (diffuse + specular) * nl;
}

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

    color += evaluateLight(n, v, l, base.rgb) * light.sunRadiance.rgb * light.sunRadiance.w;

    outColor = vec4(color, base.a);
}