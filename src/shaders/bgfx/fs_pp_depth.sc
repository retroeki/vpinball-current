// license:GPLv3+

// The depth buffer as a picture that can be read back: 24 bits in red (the high ones), green and blue

$input v_texcoord0

#include "common.sh"

#ifdef TARGET_essl
	uniform highp sampler2D tex_depth; // the default precision of a sampler is too low to tell a ball from what is above it
#else
	SAMPLER2D(tex_depth, 4);
#endif

void main()
{
	float d = clamp(texNoLod(tex_depth, v_texcoord0).x, 0.0, 0.9999999);
	vec3 e = fract(d * vec3(1.0, 255.0, 65025.0));
	gl_FragColor = vec4(e.x - e.y * (1.0 / 255.0), e.y - e.z * (1.0 / 255.0), e.z, 1.0);
}
