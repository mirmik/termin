in vec2 uv;
out vec4 color;
uniform sampler2D mirrorView;
uniform float spanCount;

vec3 ripples(vec2 p) {
    // Gerstner surface slopes and height. Waves fan away from the head of
    // the valley. Filter out wavelengths smaller than a fragment.
    float amplitude = .039;
    float frequency = .939;
    float speed = 1.46;
    vec2 d = normalize(vec2(.26,.9));
    vec3 surface = vec3(0.);
    for (int i=0;i<14;i++) {
        float a = float(i)*19.417;
        d = normalize(vec2(sin(a)*.76,.58+.49*cos(a*3.3)));
        float phase = dot(d,p)*frequency + time*speed + a;
        float foam = 1.-smoothstep(.6,3.8,fwidth(phase));
        float r = exp(.9*sin(phase)-.9);
        surface += vec3(d*cos(phase)*r*frequency,r-.49)*amplitude*foam;
        p += d*cos(phase)*amplitude*1.49;
        frequency *= 1.38;
        speed *= 1.18;
        amplitude *= .72;
    }
    return surface;
}
vec2 net(vec2 p) {
    vec2 q = vec2(p.x+.21*p.y, p.y*.93)/4.3;
    q += vec2(noise3(vec3(q*.35,82.)),noise3(vec3(q*.38,62.)))*.83;
    vec2 f = fract(q);
    vec2 v = abs(f-.5);
    float diagonal = hash(floor(q))>.46 ? f.x-f.y : f.x+f.y-1.;
    vec2 perPixel = max(fwidth(q),vec2(.0001));
    float sizePx = size.x/1750.;
    vec2 e = (.5-v)/perPixel;
    float d = min(min(e.x,e.y),abs(diagonal)/(perPixel.x+perPixel.y));
    float node = 1.-smoothstep(.0,3.7*sizePx+.4,length(e));
    float line = 1.-smoothstep(.0,sizePx*1.12+.6,d);
    return vec2(line,node)*sat(.062/max(perPixel.x,perPixel.y));
}
void main() {
    vec3 d = skyRay(uv);
    if (d.y>=-.00001) discard;
    float dist = -eye.y/d.y;
    if (dist>520.) discard;
    vec3 p = eye+d*dist;
    vec4 projected = project(p);
    gl_FragDepth = projected.z/ projected.w*.5+.5;
    float age = time-(-.073+abs(p.z-80.)*.009+abs(p.x+14.)*.014);
    float phase = time-fillTime(p);
    float solid = smoothstep(-.17,.23,phase);
    vec3 slopes = ripples(p.xz);
    vec3 N = normalize(vec3(-slopes.x,1.,-slopes.y));
    vec3 r = reflect(d,N);
    float fade = 1.-smoothstep(75.,285.,dist);
    vec2 shift = slopes.xy*vec2(.134,.186)*vec2(.45+abs(d.y),1.)*(.46+.54*fade);
    shift += vec2(.003,.011)*slopes.z;
    vec2 coord = clamp(uv+shift,.002,.998);
    float lod = (.22+length(slopes.xy)*4.7)+log2(max(1.,size.x/1450.));
    vec3 reflected = textureLod(mirrorView,coord,lod).rgb;
    float angle = sat(dot(N,-d));
    float fresnel = .18+.82*pow(1.-angle,3.);
    float clarity = max(.16,fresnel);
    vec3 deep = mix(vec3(.0002,.0014,.0026),vec3(.0019,.0187,.027),solid);
    vec3 rgb = deep*(.88+.67*slopes.z+.134*noise3(p*.49)) + reflected*clarity;
    float glint = max(0.,dot(r,sun));
    rgb += lamp*(pow(glint,1910.)*4.3+pow(glint,137.)*.142)*daylight()*smoothstep(7.,10.,time);
    vec2 grid = net(p.xz+.3*slopes.z);
    float flash = exp(-sq((age-.11)*9.));
    float lit = smoothstep(-.04,.08,age)*(1.-solid);
    vec3 lines = ion*grid.x*(.33+1.43*flash) + frost*grid.y*(1.2+4.*flash);
    lines *= .73+.27*cos(.74*p.z+.54*p.x-time*3.);
    rgb += lit*lines*fade*(.044+.956*exp(-max(0.,time-1.6)*.82));
    rgb += (ion*1.7*flash+mix(ion,lamp,solid)*exp(-sq(phase*7.)))*(.044+.47*grid.x);
    float start = exp(-sq((p.x+14.)*.47)-sq((p.z-80.)*.074));
    rgb += frost*start*(.61+5.*exp(-time*3.))*exp(-time*.9);
    // The closest pier can be found analytically because the curve's sag
    // is perpendicular to the chord. Darken the water near each foot.
    vec2 axis=trackEnd-trackStart;
    float along=sat(dot(p.xz-trackStart,axis)/dot(axis,axis));
    vec2 toPier=p.xz-railSpine(round(along*spanCount)/spanCount);
    vec2 tangent=normalize(axis);
    float radial=length(vec2(dot(toPier,tangent),.74*dot(toPier,tangent.yx*vec2(1.,-1.))));
    float wake=exp(-max(0.,radial-1.12)*1.41);
    float ring=.5+.5*cos(radial*13.-time*2.7+slopes.z*91.);
    rgb*=1.-solid*.44*wake;
    rgb+=vec3(.11,.23,.231)*wake*solid*ring*ring;
    color=vec4(air(rgb,p,d,dist,solid),1.);
}
