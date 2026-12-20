uniform float trainProgress;
in vec3 vertex;
in vec3 normal;
in vec2 coord;
in float material;
in float seed;
in float edgeWeight;
out vec3 p;
out vec3 n;
out vec2 st;
flat out int kind;
flat out float key;
flat out float edge;
noperspective out vec3 bary;
void main() {
    p = vertex;
    if(material==8.) {
        float drift=coord.y*coord.y;
        p.x+=drift*.51*sin(19.*coord.y-time*2.+seed*21.);
        p.z+=drift*.32*cos(23.*coord.y-time*2.6+seed*12.);
    }
    n = normal;
    if(material==10.) {
        vec2 delta=trackEnd-trackStart;
        vec2 side=normalize(vec2(delta.y,-delta.x));
        float s=trainProgress-.147*coord.y;
        p.xz=railSpine(s)+side*vertex.x;
        vec2 tangent=normalize(delta+side*bow*pi*cos(s*pi));
        n.xz=vec2(tangent.y,-tangent.x)*normal.x-tangent*normal.z;
    }
    st = coord;
    kind = int(material);
    key = seed;
    edge = edgeWeight;
    bary = vec3(0.);
    bary[gl_VertexID%3] = 1.;
    gl_Position = project(p);
}
