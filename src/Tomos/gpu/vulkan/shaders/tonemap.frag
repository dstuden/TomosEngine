#version 450

// Final pass: exposure -> ACES-fitted curve -> grade in display space -> vignette.
// The swapchain is sRGB, so the result is written back as linear.

layout( set = 0, binding = 0 ) uniform sampler2D tHdr;

// Mirrors TGradePush (TPostTonemap.cc).
layout( push_constant ) uniform Grade
{
    vec4 exposureContrastSaturation;  // xyz; w = vignette strength
    vec4 lift;
    vec4 gamma;
    vec4 gain;
    vec4 tint;
    vec4 vignetteColor;
    vec4 vignetteShape;  // x radius, y softness, z aspect
} grade;

layout( location = 0 ) in vec2 vUV;
layout( location = 0 ) out vec4 outColor;

// Narkowicz ACES fit.
vec3 acesFitted( vec3 p_x )
{
    return clamp( ( p_x * ( 2.51 * p_x + 0.03 ) ) / ( p_x * ( 2.43 * p_x + 0.59 ) + 0.14 ), 0.0, 1.0 );
}

void main()
{
    const float exposure   = grade.exposureContrastSaturation.x;
    const float contrast   = grade.exposureContrastSaturation.y;
    const float saturation = grade.exposureContrastSaturation.z;

    vec3 c = acesFitted( texture( tHdr, vUV ).rgb * exposure );

    // Grade in an approximately perceptual (gamma 2.2) space.
    c = pow( c, vec3( 1.0 / 2.2 ) );
    c = c * grade.gain.rgb + grade.lift.rgb * ( 1.0 - c );
    c = pow( max( c, 0.0 ), 1.0 / grade.gamma.rgb );
    c = ( c - 0.5 ) * contrast + 0.5;
    c = mix( vec3( dot( c, vec3( 0.2126, 0.7152, 0.0722 ) ) ), c, saturation );
    c *= grade.tint.rgb;

    const vec2  p        = ( vUV - 0.5 ) * vec2( grade.vignetteShape.z, 1.0 );
    const float vignette = smoothstep( grade.vignetteShape.x, grade.vignetteShape.x + grade.vignetteShape.y, length( p ) ) * grade.exposureContrastSaturation.w;
    c = mix( c, grade.vignetteColor.rgb, vignette );

    outColor = vec4( pow( clamp( c, 0.0, 1.0 ), vec3( 2.2 ) ), 1.0 );
}
