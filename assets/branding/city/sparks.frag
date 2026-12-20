in vec2 at;
flat in float energy;
flat in vec3 hue;
flat in int style;
out vec4 color;
void main() {
    float light;
    if(style==0) {
        light=(exp(-49.*at.x*at.x)+.16*exp(-6.*at.x*at.x))*sq(1.-at.y);
    } else {
        float d = dot(vec2(at.x,at.y*2.-1.),vec2(at.x,at.y*2.-1.));
        light=exp(-31.*d)+.1*exp(-4.9*d);
    }
    color=vec4(hue*(light*energy),0.);
}
