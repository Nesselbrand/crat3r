#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;

layout(location = 2) in vec3 inNormal;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec3 position;
layout(set = 1, binding = 0) uniform Camera {
  mat4 viewProj;
  mat4 sunViewProj;
} camera;

layout(location = 0) out vec2 fragUv;

layout(push_constant) uniform PushConstants {
  mat4 model;
  mat4 normalMatrix;
} pc;

layout(location = 3) out vec4 lightPosition;

void main() {
  vec4 world = pc.model * vec4(inPos, 1.0);
  lightPosition = camera.sunViewProj * world;
  position = world.xyz;
  normal = mat3(pc.normalMatrix) * inNormal;
  gl_Position = camera.viewProj * world;
  fragUv = inUv;
}
