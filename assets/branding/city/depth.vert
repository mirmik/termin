in vec3 vertex;
in float material;
void main() {
    // Flowing water and transit lights do not cast permanent shadows.
    gl_Position = material>=8. ? vec4(2.,2.,2.,1.) : vec4(sunView(vertex),1.);
}
