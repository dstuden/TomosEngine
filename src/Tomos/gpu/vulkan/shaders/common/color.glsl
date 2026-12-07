vec3 linearToSrgb( vec3 p_c ) { return mix( p_c * 12.92, 1.055 * pow( p_c, vec3( 1.0 / 2.4 ) ) - 0.055, step( 0.0031308, p_c ) ); }

vec3 srgbToLinear( vec3 p_c ) { return mix( p_c / 12.92, pow( ( p_c + 0.055 ) / 1.055, vec3( 2.4 ) ), step( 0.04045, p_c ) ); }
