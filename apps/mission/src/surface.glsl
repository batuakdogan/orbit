// Static equirectangular maps. Cesium supplies the Sun and inverse view at the
// worker's UTC. Use the WGS84 geodetic normal, including at oblique camera angles.
uniform sampler2D dayMap;
uniform sampler2D nightMap;
uniform sampler2D cloudMap;
uniform float lights;
uniform float clouds;

czm_material czm_getMaterial(czm_materialInput surface) {
    czm_material result = czm_getDefaultMaterial(surface);
    vec3 world = (czm_inverseView * vec4(-surface.positionToEyeEC, 1.0)).xyz;
    vec3 normal = normalize(world * vec3(1.0, 1.0, 1.006739497));
    vec2 uv = czm_ellipsoidTextureCoordinates(normal);
    vec3 view = normalize(czm_viewerPositionWC - world);
    float cosine = dot(normal, czm_sunDirectionWC);
    float day = smoothstep(-0.095, 0.22, cosine);
    float edge = 1.0 - max(0.0, dot(normal, view));

    vec3 albedo = texture(dayMap, uv).rgb;
    // Reduce the bathymetric map's cyan bias, weighted by blue dominance.
    float water = smoothstep(0.045, 0.18, albedo.b - max(albedo.r, albedo.g));
    albedo *= mix(vec3(1.08, 1.065, 1.01), vec3(0.54, 0.58, 0.68), water);
    float coverage = clouds * smoothstep(0.10, 0.96, texture(cloudMap, uv).r);
    vec3 lit = mix(albedo, vec3(1.0, 0.995, 0.98), 0.83 * coverage);
    lit *= 0.76 + 0.39 * sqrt(max(0.0, cosine));
    lit += vec3(0.016,0.024,0.026) * (1.0 - water);
    lit *= mix(vec3(1.0, 0.83, 0.71), vec3(1.0), smoothstep(0.0, 0.24, cosine));

    vec3 night = texture(nightMap, uv).rgb;
    // Derive light intensity only from bright, warm pixels in Black Marble.
    float intensity = smoothstep(0.1, 0.94, night.r) * lights;
    vec3 dark = albedo * vec3(0.096, 0.127, 0.19) + vec3(0.009, 0.016, 0.035);
    dark += coverage * vec3(0.055, 0.066, 0.087);
    dark += mix(vec3(1.0, 0.52, 0.17), vec3(1.0, 0.83, 0.54), intensity)
            * intensity * (1.0 - 0.55 * coverage) * 1.33;

    vec3 color = mix(dark, lit, day);
    float haze = edge * edge * (0.11 + 0.89 * smoothstep(-0.16, 0.30, cosine));
    color = mix(color, vec3(0.29, 0.56, 0.94), 0.48 * haze);
    color += vec3(0.16, 0.34, 0.55) * haze * pow(edge, 7.0);
    result.diffuse = color;
    result.alpha = 1.0;
    return result;
}
