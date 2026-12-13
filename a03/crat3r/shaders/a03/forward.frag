#version 450

// TODO: Assignment 3.4
// First, add the shadow sampler. You can display the contents of the shadow map with this very dirty trick:
// outColor = vec4(vec3(texture(shadowSampler, gl_FragCoord.xy / vec2(1920, 1080)).r), 1.0);
//
// Next, add an input for the light-space fragment position. Then, to determine whether the fragment is in shadow,
// first, perform the perspective divide on the light-space fragment position. The resulting xy-position is the
// shadow map coordinate in the range [-1,1]. The z-coordinate is the distance from the fragment to the light.
// Look up the depth in the shadow map and compare the depth values to determine if the fragment is in shadow.
// If so, set the diffuse and specular terms to zero. You may now notice severe shadow acne. Add a small depth
// bias to counteract this phenomenon.

// TODO: Assignment 3.5
// Now, implement percentage-closer filtering for the shadow evaluation. Instead of sampling the shadow map at
// a single location, which creates hard shadows, sample it at multiple locations. Iterate through a small
// kernel (e.g. 3x3) and apply a small offset before sampling the shadow map. Hint: you may use 'textureSize'
// to obtain the size of a texture.

// TODO: Assignment 3.6
// For point lights, first declare a light struct and add the array of point lights to the uniform buffer.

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

layout(set = 1, binding = 1) uniform Lighting {
  vec4 cameraAmbient;
  vec4 sunDirection;
  vec4 sunRadiance;
} light;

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

void main() {
  vec4 base = ubo.baseColor;
  if (ubo.hasTexture != 0) base *= texture(texSampler, fragUv);
  vec3 n = normalize(normal);
  vec3 v = normalize(light.cameraAmbient.xyz - position);
  vec3 l = -light.sunDirection.xyz;
  vec3 color = light.cameraAmbient.w * base.rgb;
  color += evaluateLight(n, v, l, base.rgb) * light.sunRadiance.rgb * light.sunRadiance.w;
  outColor = vec4(color, base.a);
}
