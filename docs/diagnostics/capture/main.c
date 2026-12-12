#include <tc_profiler.h>
#include <stdio.h>

static int record(void) {
    tc_profiler_begin_frame();
    tc_frame_profile* frame = tc_profiler_current_frame();
    if (!frame) return -1;
    const int number = frame->frame_number;
    tc_profiler_begin_section("Work");
    tc_profiler_end_section();
    tc_profiler_end_frame();
    return number;
}

static int measure(tc_profiler_capture* a, tc_profiler_capture* b) {
    tc_profiler_capture_set_active(a, true);
    const int first = record();
    const tc_frame_profile* baseline = tc_profiler_capture_find(a, first);
    if (!baseline || baseline->sections_profiled || baseline->section_count) return 1;

    tc_profiler_capture_set_profiling(b, true);
    tc_profiler_capture_set_active(b, true);
    const int both = record();
    tc_profiler_capture_set_active(b, false);
    const int last = record();

    tc_profiler_clear_history();
    if (!tc_profiler_publish_gpu_frame_timing(both, 2.5) ||
        !tc_profiler_publish_gpu_frame_timing(both, 1.25)) return 2;

    const tc_frame_profile* shared_a = tc_profiler_capture_find(a, both);
    const tc_frame_profile* shared_b = tc_profiler_capture_find(b, both);
    const tc_frame_profile* final = tc_profiler_capture_find(a, last);
    if (!shared_a || !shared_b || !final) return 3;
    if (shared_a->section_count != 1 || shared_b->section_count != 1 ||
        shared_a->sections == shared_b->sections || final->sections_profiled) return 4;
    if (!shared_a->has_gpu_duration || !shared_b->has_gpu_duration ||
        shared_a->gpu_duration_ms != 3.75 || shared_b->gpu_duration_ms != 3.75) return 5;

    printf("A %d   overwritten %d   B %d   history %d\n",
           tc_profiler_capture_count(a), tc_profiler_capture_overwritten_count(a),
           tc_profiler_capture_count(b), tc_profiler_history_count());
    printf("frame %d   sections %d   device %.2f ms\n",
           both, shared_b->section_count, shared_b->gpu_duration_ms);
    return tc_profiler_capture_find(a, first) ? 6 : 0;
}

int main(void) {
    tc_profiler_capture* a = tc_profiler_capture_create(2);
    tc_profiler_capture* b = tc_profiler_capture_create(2);
    const int result = (a && b) ? measure(a, b) : 7;
    tc_profiler_capture_destroy(b);
    tc_profiler_capture_destroy(a);
    if (result) fprintf(stderr, "Capture check failed at %d\n", result);
    return result;
}
