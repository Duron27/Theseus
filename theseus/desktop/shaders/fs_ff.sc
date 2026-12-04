$input v_color0, v_texcoord0

// Fixed-function emulator fragment shader. Port of the GLSL ubershader
// in d3d8_sdl.h (around line 1218). Texture-combiner flag set comes
// in as packed vec4s; same logic as the GL version.

#include <bgfx_shader.sh>

SAMPLER2D(s_tex0, 0);
SAMPLER2D(s_tex1, 1);

// .x = fragColorOp (0=v_Color, 1=texture, 2=multiply, 3=add)
// .y = fragAlphaOp (0=v_Color.a, 1=tex.a, 2=multiply)
// .z = hasTex1     (0/1)
// .w = tex1AlphaOp (0=none, 1=multiply alpha by tex1.a)
uniform vec4 u_FfFragFlags1;
// .x = tex1ColorOp (0=none, 1=add tex1.rgb)
// .y = alphaRef    (>0 enables alpha test)
uniform vec4 u_FfFragFlags2;

void main()
{
#if defined(THESEUS_X360)
	// The Xbox 360 build: xost won't take branch-assigned locals beside a
	// discard, so each op is picked by 0/1 weights and the alpha test is one
	// discard at the end. Same result as the branches below for every flag.
	float colorOp   = u_FfFragFlags1.x;
	float alphaOp   = u_FfFragFlags1.y;
	float hasTex1   = step(0.5, abs(u_FfFragFlags1.z));
	float t1Alpha   = step(0.5, u_FfFragFlags1.w) * (1.0 - step(1.5, u_FfFragFlags1.w));
	float t1Color   = step(0.5, u_FfFragFlags2.x) * (1.0 - step(1.5, u_FfFragFlags2.x));
	float alphaRef  = u_FfFragFlags2.y;

	vec4 tex   = texture2D(s_tex0, v_texcoord0);
	vec4 tex1v = texture2D(s_tex1, v_texcoord0);

	// int(x) truncates; the ops are whole numbers, so x < 0.5 is op 0 and so on.
	float c0 = 1.0 - step(0.5, colorOp);
	float c1 = step(0.5, colorOp) * (1.0 - step(1.5, colorOp));
	float c2 = step(1.5, colorOp) * (1.0 - step(2.5, colorOp));
	float c3 = step(2.5, colorOp);
	vec3 color = v_color0.rgb * c0 + tex.rgb * c1 + v_color0.rgb * tex.rgb * c2 + (v_color0.rgb + tex.rgb) * c3;

	float a0 = 1.0 - step(0.5, alphaOp);
	float a1 = step(0.5, alphaOp) * (1.0 - step(1.5, alphaOp));
	float a2 = step(1.5, alphaOp);
	float alpha = v_color0.a * a0 + tex.a * a1 + v_color0.a * tex.a * a2;

	alpha = mix(alpha, alpha * tex1v.a, hasTex1 * t1Alpha);
	color = mix(color, clamp(color + tex1v.rgb, 0.0, 1.0), hasTex1 * t1Color);

	// alphaRef > 0 && alpha < alphaRef, as one comparison (no short-circuit branch).
	if (min(alphaRef, alphaRef - alpha) > 0.0) discard;
	gl_FragColor = vec4(color, alpha);
#else
	int colorOp    = int(u_FfFragFlags1.x);
	int alphaOp    = int(u_FfFragFlags1.y);
	int hasTex1    = int(u_FfFragFlags1.z);
	int t1AlphaOp  = int(u_FfFragFlags1.w);
	int t1ColorOp  = int(u_FfFragFlags2.x);
	float alphaRef = u_FfFragFlags2.y;

	vec4 tex = texture2D(s_tex0, v_texcoord0);

	vec3 color;
	if      (colorOp == 0) color = v_color0.rgb;
	else if (colorOp == 1) color = tex.rgb;
	else if (colorOp == 2) color = v_color0.rgb * tex.rgb;
	else                   color = v_color0.rgb + tex.rgb; // D3DTOP_ADD

	float alpha;
	if      (alphaOp == 0) alpha = v_color0.a;
	else if (alphaOp == 1) alpha = tex.a;
	else                   alpha = v_color0.a * tex.a;

	if (hasTex1 != 0) {
		vec4 tex1v = texture2D(s_tex1, v_texcoord0);
		if (t1AlphaOp == 1) alpha = alpha * tex1v.a;
		if (t1ColorOp == 1) color = clamp(color + tex1v.rgb, 0.0, 1.0);
	}

	vec4 finalColor = vec4(color, alpha);
	if (alphaRef > 0.0 && finalColor.a < alphaRef) discard;
	gl_FragColor = finalColor;
#endif
}
