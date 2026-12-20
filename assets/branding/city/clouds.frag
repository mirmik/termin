// The cloud dome is evaluated once per shot. Rays integrate a finite layer
// of anisotropic noise. Secondary rays trace the low sun through the cloud.
in vec2 uv;
out vec4 color;

float density(vec3 p) {
    float h = (p.y-17.)/31.;
    float profile = smoothstep(.0,.27,h)*(1.-smoothstep(.38,1.,h));
    vec3 q = (p+vec3(57.,-8.,86.))*vec3(.118,.182,.128);
    q += .78*vec3(noise3(q*.61),noise3(q*.57+vec3(19.)),noise3(q*.48));
    float billows = .415*noise3(q) + .26*noise3(q*2.03) + .159*noise3(q*4.05)
                    + .092*noise3(q*8.15) + .056*noise3(q*16.5) + .03*noise3(q*34.);
    float shelf = smoothstep(.091,.275,p.y/(length(p.xz)+.01));
    float aperture = exp(-12.*length(normalize(p)-sun));
    float gap = 1.-smoothstep(.008,.198,length(normalize(p)-orbit));
    return max(0.,billows-.665+.13*profile+.086*shelf-.176*aperture-.211*gap);
}
void main() {
    vec3 ray = normalize(vec3((uv-.5)*vec2(3.12,2.1),1.));
    float d = length(ray-sun);
    float y = max(ray.y,0.);
    vec3 base = mix(vec3(1.,.588,.328),vec3(.002,.059,.13),1.-exp(-y*11.));
    base *= .39+.61*exp(-6.2*d);
    base += lamp*(.73*exp(-7.*d)+4.06*exp(-31.*d));
    if(ray.y<.03) {color=vec4(base,1.); return;}
    float t = 17./ray.y;
    float end = min(355.,48./ray.y);
    float stepLen = max(.22,(end-t)/177.);
    t += hash(gl_FragCoord.xy)*stepLen;
    float trans = 1.;
    vec3 rgb = vec3(0.);
    for (int i=0;i<179 && t<end && trans>.003;i++) {
        vec3 p = ray*t;
        float rho = density(p);
        if (rho>.0001) {
            float optical = 0.;
            float dx = .48;
            for (int j=0;j<7;j++) {
                optical += density(p+sun*dx)*dx;
                dx *= 1.87;
            }
            float irradiance = exp(-2.87*optical);
            float h = sat((p.y-17.)/31.);
            float a = 1.-exp(-rho*stepLen*2.08);
            vec3 cool = mix(vec3(.002,.012,.022),vec3(.048,.107,.18),h*h);
            vec3 warm = mix(vec3(.93,.38,.16),vec3(.21,.56,.67),sat(2.6*d));
            vec3 tint = cool + warm*(.46+2.18*exp(-d*6.4))*irradiance;
            tint += lamp*(.27*exp(-.60*optical)+.021)*exp(-d*7.);
            tint = mix(tint,base,smoothstep(88.,415.,t)*.72);
            rgb += a*trans*tint;
            trans *= 1.-a;
        }
        t += stepLen;
    }
    color = vec4(rgb+trans*base,trans);
}
