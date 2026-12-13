#version 450

layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 position;
layout(location = 0) in vec2 fragUv;

layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

layout(binding = 1) uniform UniformBuffer {
  vec4 baseColor;
  uint hasTexture;
  float metallic;
  float roughness;
} ubo;

const float PI = 3.14159265358979323846264338327950288;
const float INV_PI = 1.0 / PI;

struct PointLight {
  vec3 pos;
  float radius;
  vec3 col;
  float intensity;
};

layout(set = 1, binding = 1) uniform Lighting {
  vec4 cameraAmbient;
  vec4 sunDirection;
  vec4 sunRadiance;
  PointLight lights[8];
  uint lightCount;
  uint tileColumns;
  uint tileSize;
  uint showTiles;
} light;

layout(std430, set = 1, binding = 3) readonly buffer Tiles {
  uint masks[];
};

float schlickGGX(float cosine, float k) {
  return cosine / (cosine * (1.0 - k) + k);
}

vec3 evaluateLight(vec3 n, vec3 v, vec3 l, vec3 albedo) {
  float nl = dot(n, l);
  float nv = dot(n, v);
  if (nl <= 0.0 || nv <= 0.0) return vec3(0.0);

  vec3 halfVector = normalize(l + v);
  float nh = clamp(dot(n, halfVector), 0.0, 1.0);
  float vh = clamp(dot(v, halfVector), 0.0, 1.0);
  float r = clamp(ubo.roughness, 0.045, 1.0);
  float a2 = r * r * r * r;
  float d = (1.0 - nh * nh) + nh * nh * a2;
  float distribution = a2 / (PI * d * d);
  float k = (r + 1.0) * (r + 1.0) / 8.0;
  float geometry = schlickGGX(nl, k) * schlickGGX(nv, k);
  vec3 f0 = mix(vec3(0.04), albedo, ubo.metallic);
  vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
  vec3 specular = distribution * geometry * fresnel / max(4.0 * nl * nv, 0.00001);
  vec3 diffuse = (1.0 - fresnel) * (1.0 - ubo.metallic) * albedo * INV_PI;
  return (diffuse + specular) * nl;
}

layout(location = 3) in vec4 lightPosition;
layout(set = 1, binding = 2) uniform sampler2D shadowMap;

float visibility() {
  vec3 p = lightPosition.xyz / lightPosition.w;
  vec2 size = vec2(textureSize(shadowMap, 0));
  vec3 receiver = vec3((p.xy * 0.5 + 0.5) * size, p.z);
  vec3 plane = cross(dFdx(receiver), dFdy(receiver));
  if (p.z < 0.0 || p.z > 1.0 || any(greaterThan(abs(p.xy), vec2(1.0)))) return 1.0;
  if (plane.z <= 1e-8) return 0.0;
  vec2 slope = -plane.xy / plane.z;
  float bias = 0.06 / size.x;
  vec2 center = floor(receiver.xy) + 0.5;
  float lit = 0.0;

  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      vec2 sampleCenter = center + vec2(x, y);
      float depth = textureLod(shadowMap, sampleCenter / size, 0.0).r;
      float correction = dot(slope, sampleCenter - receiver.xy);
      float reference = p.z + clamp(correction, -10.0 / size.x, 10.0 / size.x);
      lit += step(reference - bias, depth);
    }
  }
  return lit / 9.0;
}

void main() {
  vec4 base = ubo.baseColor;
  if (ubo.hasTexture != 0) base *= texture(texSampler, fragUv);
  vec3 n = normalize(normal);
  vec3 v = normalize(light.cameraAmbient.xyz - position);
  vec3 l = -light.sunDirection.xyz;
  uvec2 tile = uvec2(gl_FragCoord.xy) / light.tileSize;
  uint mask = masks[tile.y * light.tileColumns + tile.x];
  if (light.showTiles != 0u) {
    float fraction = float(bitCount(mask)) / float(max(light.lightCount, 1u));
    outColor = vec4(fraction, 0.2, 1.0 - fraction, 1.0);
    return;
  }
  vec3 color = light.cameraAmbient.w * base.rgb;
  if (light.sunRadiance.w > 0.0)
    color += visibility() * evaluateLight(n, v, l, base.rgb) * light.sunRadiance.rgb * light.sunRadiance.w;
  while (mask != 0u) {
    int i = findLSB(mask);
    mask &= mask - 1u;
    PointLight point = light.lights[i];
    vec3 delta = point.pos - position;
    float d2 = dot(delta, delta);
    float ratio = d2 / (point.radius * point.radius);
    if (ratio >= 1.0 || d2 == 0.0) continue;
    float window = 1.0 - ratio * ratio;
    float falloff = window * window / (1.0 + d2);
    color += evaluateLight(n, v, delta * inversesqrt(d2), base.rgb) * point.col * point.intensity * falloff;
  }
  outColor = vec4(color, base.a);
}
