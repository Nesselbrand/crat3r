#version 450

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 position;
layout(location = 3) in vec4 lightPosition;

layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

layout(set = 0, binding = 1) uniform UniformBuffer {
    vec4 baseColor;
    uint hasTexture;

    float metallic;
    float roughness;
} ubo;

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

layout(set = 1, binding = 3) readonly buffer Tiles {
    uint masks[];
};

layout(set = 1, binding = 2) uniform sampler2D shadowMap;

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

float visibility(vec3 n, vec3 l) {
    // Perspektivische Division
    vec3 p = lightPosition.xyz / lightPosition.w;

    // NDC in Texturkoordinaten umwandeln
    vec2 uv = p.xy * 0.5 + 0.5; // von [-1; 1] nach [0; 1]

    // Shadow Acne reduzieren
    float bias = max(0.0001, 0.01 * (1.0 - dot(n, l)));

    // Größe eines Texels bestimmen
    vec2 texel = 1.0 / vec2(textureSize(shadowMap, 0));

    // Beleuchtete Samples zählen
    float lit = 0.0;

    // 3x3 PCF-Kernel
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 offset = vec2(x, y) * texel;
            float depth = textureLod(shadowMap, uv + offset, 0.0).r;

            lit += step(p.z - bias, depth);
        }
    }

    // Durchschnitt der neun Tiefenvergleiche
    return lit / 9.0;
}

void main() {
    //curveball
    uvec2 tile = uvec2(gl_FragCoord.xy) / light.tileSize;

    uint tileIndex = tile.y * light.tileColumns + tile.x;

    uint mask = masks[tileIndex];






    // Materialfarbe
    vec4 base = ubo.baseColor;

    if (ubo.hasTexture != 0) { base *= texture(texSampler, fragUv); }

    // Richtungsvektoren
    vec3 n = normalize(normal);
    vec3 v = normalize(light.cameraAmbient.xyz - position);
    vec3 l = -light.sunDirection.xyz;

    // Ambient light
    vec3 color = light.cameraAmbient.w * base.rgb;

    if (light.sunRadiance.w > 0.0){
        color += visibility(n, l) * evaluateLight(n, v, l, base.rgb) * light.sunRadiance.rgb * light.sunRadiance.w;
    }

    for (uint i = 0u; i < light.lightCount; ++i) {

        //Curveball
        if ((mask & (1u << i)) == 0u) { //BitwiseUnd -> vergleich von aktuellem index mit maske
            continue;
        }

        PointLight point = light.lights[i];

        // Vektor vom Fragment zur Lichtquelle
        vec3 delta = point.pos - position;

        float d = length(delta);
        float r = point.radius;

        if (d >= r || d == 0.0) {
            continue;
        }

        float falloff = (1.0 / (d * d + 1.0)) * pow(max(1.0 - pow(d / r, 4.0), 0.0), 2.0);

        vec3 dir = normalize(delta);

        color += evaluateLight(n, v, dir, base.rgb) * point.col * point.intensity * falloff;
    }

    if (light.showTiles != 0u && mask != 0u) { //Debug ansicht
        // Position innerhalb des Tiles
        uvec2 localPos = uvec2(gl_FragCoord.xy) % light.tileSize;

        // Tile-Rand erkennen
        bool border = localPos.x == 0u || localPos.y == 0u;

        if (border) {
            float fraction = float(bitCount(mask))
            / float(max(light.lightCount, 1u));

            vec3 debugColor = vec3(fraction, 0.2, 1.0 - fraction);

            //color = mix(color, debugColor, 0.8);
        }

        if (light.showTiles != 0u && mask != 0u) { //Debug ansicht
            float fraction = float(bitCount(mask)) / float(max(light.lightCount, 1u));

            vec3 debugColor = vec3(fraction, 0.2, 1.0 - fraction);

            color = mix(color, debugColor, 0.2);
        }

        //        if (light.showTiles != 0u && mask != 0u) {
        //            uvec2 localPos = uvec2(gl_FragCoord.xy) % light.tileSize;
        //
        //            uint columns = light.tileColumns;
        //            uint rows = uint(masks.length()) / columns;
        //
        //            // Bitmasken der Nachbar-Tiles
        //            uint left = tile.x > 0u
        //            ? masks[tileIndex - 1u] : 0u;
        //
        //            uint right = tile.x + 1u < columns
        //            ? masks[tileIndex + 1u] : 0u;
        //
        //            uint top = tile.y > 0u
        //            ? masks[tileIndex - columns] : 0u;
        //
        //            uint bottom = tile.y + 1u < rows
        //            ? masks[tileIndex + columns] : 0u;
        //
        //            // Nur Grenzen der Lichteinflussbereiche zeichnen
        //            bool border =
        //            (localPos.x == 0u &&
        //            (mask & ~left) != 0u) ||
        //
        //            (localPos.x == light.tileSize - 1u &&
        //            (mask & ~right) != 0u) ||
        //
        //            (localPos.y == 0u &&
        //            (mask & ~top) != 0u) ||
        //
        //            (localPos.y == light.tileSize - 1u &&
        //            (mask & ~bottom) != 0u);
        //
        //            if (border) {
        //                float fraction = float(bitCount(mask))
        //                / float(max(light.lightCount, 1u));
        //
        //                vec3 debugColor = vec3(
        //                        fraction,
        //                        0.2,
        //                        1.0 - fraction
        //                );
        //
        //                color = mix(color, debugColor, 0.9);
        //            }
        //        }
    }

    outColor = vec4(color, base.a);
}
