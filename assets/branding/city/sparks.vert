// Instance two sprites at each selected vertex. One ray picks out the
// growing edge, the second is a mote of energy rising above the surface.
in vec3 origin;
in float randomValue;
out vec2 at;
flat out float energy;
flat out vec3 hue;
flat out int style;
const vec2 corners[6] = vec2[6](vec2(-1.,0.),vec2(1.,0.),vec2(1.,1.),
                                  vec2(-1.,0.),vec2(1.,1.),vec2(-1.,1.));
void main() {
    float a = time-birth(origin);
    float b = time-fillTime(origin);
    float r = randomValue;
    float rate = fract(127.*r);
    float strength = pow(fract(277.*r),2.);
    float rise = exp(-sq((a-.035)*2.77));
    float settled = smoothstep(-.7,.0,a)*(1.-smoothstep(-.35,.04,b));
    float sweep = exp(-sq((b-.04)*3.76));
    style = gl_VertexID/6;
    at = corners[gl_VertexID%6];
    float scale = size.x/1750.;
    vec3 anchor = origin;
    if(style==0) {
        float height = (2.+26.*r*r)*(.72+rise+.4*sweep);
        anchor.y += height*at.y;
        energy = (.95*rise+.167*settled+.55*sweep)*(.19+strength);
        hue = mix(ion,lamp,step(0.,b));
    } else {
        float drift = fract(r+.117*time*(.3+rate));
        anchor.y += drift*(5.+11.*rate);
        anchor.x += sin(rate*75.+time)*.29*drift;
        anchor.z += cos(rate*13.+time*.8)*.21*drift;
        energy = (.15*settled+2.7*rise+2.1*sweep+.049*smoothstep(.04,1.3,b))
                 *(.15+strength)*sq(sin(drift*pi))*(.56+.44*sin(119.*r+time*3.1));
        hue = mix(frost,vec3(1.,.72,.35),smoothstep(-.3,.12,b));
    }
    gl_Position=project(anchor);
    if(gl_Position.w<.5 || energy<.0007) {
        gl_Position=vec4(2.,2.,2.,1.);
        return;
    }
    float dist=gl_Position.w;
    float radius=clamp(115./dist,.38,1.74)*scale;
    energy*=1.-smoothstep(122.,271.,dist);
    vec2 shift=style==0 ? vec2(at.x*2.7*radius,0.) : vec2(at.x,2.*at.y-1.)*6.*radius;
    gl_Position.xy+=shift*2.*dist/size;
    gl_Position.z-=.19/dist;
}
