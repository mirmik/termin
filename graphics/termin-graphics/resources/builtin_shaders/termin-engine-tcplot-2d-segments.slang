import termin_prelude;

struct Tcplot2DSegmentsDraw {
    column_major float4x4 u_matrix;
    float4 u_color;
    float4 u_view; // viewport size, width, connected
    float4 u_offsets; // logical plot pixel to framebuffer pixel transform, row major
};

[[TerminScope("draw")]]
ConstantBuffer<Tcplot2DSegmentsDraw> tcplot2d_segments_draw;

struct VertexInput {
    float2 corner : POSITION; // endpoint (0 or 1), side (-1 or +1)
    float4 endpoints : SEGMENT;
    float4 extra : SEGMENTEXTRA; // pixel offsets, or the two neighbouring samples of a polyline
};

struct VertexOutput {
    float4 position : SV_Position;
};

float2 to_px(float2 point) {
    float4 clip = mul(tcplot2d_segments_draw.u_matrix, float4(point, 0.0, 1.0));
    return clip.xy * (0.5 * tcplot2d_segments_draw.u_view.xy);
}

float2 offset_px(float2 delta) {
    float4 m = tcplot2d_segments_draw.u_offsets;
    return float2(dot(delta, m.xy), dot(delta, m.zw));
}

float2 normal_to(float2 dir) {
    return float2(-dir.y, dir.x) / max(length(dir), 1e-8);
}

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    float4 view = tcplot2d_segments_draw.u_view;
    bool connected = view.w != 0.0;
    bool at_end = input.corner.x != 0.0;
    float2 a = to_px(input.endpoints.xy);
    float2 b = to_px(input.endpoints.zw);
    if (!connected) {
        a += offset_px(input.extra.xy);
        b += offset_px(input.extra.zw);
    }

    float2 normal = normal_to(b - a);
    if (connected && any(a != b)) {
        // Adjacent segments calculate the same join, including under
        // non-uniform pan/zoom. Limit spikes at sharp reversals to 4x.
        float2 other = at_end ? to_px(input.extra.zw) - b : a - to_px(input.extra.xy);
        float2 adjacent = normal_to(other);
        float denominator = 1.0 + dot(normal, adjacent);
        if (denominator >= 0.125)
            normal = (normal + adjacent) / denominator;
    }
    float2 px = (at_end ? b : a) + normal * (input.corner.y * 0.5 * view.z);
    VertexOutput output;
    output.position = termin_to_native_clip(float4(2.0 * px / view.xy, 0.0, 1.0));
    return output;
}

struct FragmentOutput {
    float4 color : SV_Target0;
};

[shader("fragment")]
FragmentOutput fs_main(VertexOutput input) {
    FragmentOutput output;
    output.color = tcplot2d_segments_draw.u_color;
    return output;
}
