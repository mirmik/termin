in vec2 uv;
out vec4 color;
uniform sampler2D exposure;

vec3 film(vec3 x) {
    vec3 tone = (x*(2.51*x+.03))/(x*(2.43*x+.59)+.14);
    return clamp(tone,0.,1.);
}

void main() {
    float dark = 1.-daylight();
    vec3 rgb = textureLod(exposure,uv,0.).rgb;
    rgb = film(rgb*(.85+.59*dark));
    float gray = dot(rgb,vec3(.213,.715,.072));
    rgb = mix(vec3(gray),rgb,1.107);
    rgb *= vec3(.99,1.,.992);
    rgb = pow(max(rgb,0.),vec3(.4545));
    float grain = hash(uv*size+fract(time)*133.);
    color = vec4(rgb+(grain-.5)/223.,1.);
}
