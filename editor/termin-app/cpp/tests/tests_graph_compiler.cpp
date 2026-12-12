#include "guard_main.h"
#include "pipeline_test_support.hpp"

#include <termin/render/frame_graph_capture.hpp>
#include <termin/render/frame_graph_schedule.hpp>
#include <termin/render/graph_alias_pass.hpp>
#include <termin/render/graph_compiler.hpp>
#include <termin/render/render_pipeline.hpp>
#include <termin/render/tc_pass.hpp>
#include <termin/render/tc_pipeline_template.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <tcbase/trent/json.h>

extern "C" {
#include "inspect/tc_inspect_pass_adapter.h"
#include "render/tc_frame_graph.h"
#include "render/tc_pass.h"
#include "render/tc_pipeline.h"
}

using termin::RenderPipeline;
using termin::ResourceSpec;
using termin::TcPipelineTemplate;
using termin::test::make_empty_pipeline_template;

TEST_CASE("Graph compiler preserves FBO resource params on generated names") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "DepthPass", "x": 81.0, "y": -17.0 },
    {
      "type": "FBO",
      "x": -263.0,
      "y": -78.0,
      "node_type": "resource",
      "params": {
        "format": "r32f",
        "samples": "4",
        "size_mode": "fixed",
        "width": 1024,
        "height": 1024
      }
    }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 0, "to_socket": "input_res" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);

    const ResourceSpec* fbo_spec = nullptr;
    for (size_t i = 0; i < pipeline->spec_count(); i++) {
        const ResourceSpec* spec = pipeline->get_spec_at(i);
        REQUIRE(spec != nullptr);
        if (spec->resource == "fbo_1") {
            fbo_spec = spec;
            break;
        }
    }

    REQUIRE(fbo_spec != nullptr);
    REQUIRE(fbo_spec->format.has_value());
    CHECK(*fbo_spec->format == "r32f");
    CHECK(fbo_spec->samples == 4);
    REQUIRE(fbo_spec->size.has_value());
    CHECK(fbo_spec->size->first == 1024);
    CHECK(fbo_spec->size->second == 1024);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler treats render target input as external resources") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -420.0, "y": -80.0 },
    {
      "type": "FBO",
      "node_type": "resource",
      "x": -263.0,
      "y": -78.0,
      "params": { "format": "r32f", "size_mode": "fixed", "width": 1024, "height": 1024 }
    },
    { "type": "DepthPass", "x": 81.0, "y": -17.0 },
    { "type": "PipelineOutput", "node_type": "pipeline_output", "x": 409.0, "y": 40.0 }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 2, "to_socket": "input_res" },
    { "from_node": 0, "from_socket": "color", "to_node": 2, "to_socket": "output_res_target" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    REQUIRE(naming.socket_names.count("0") == 1u);
    CHECK(naming.socket_names["0"]["color"] == "RT_COLOR");
    CHECK(naming.socket_names["2"]["input_res"] == "fbo_1");
    CHECK(naming.socket_names["2"]["output_res"] == "DepthPass_2_output_res");
    CHECK(naming.socket_names["3"]["color"] == "DepthPass_2_output_res");
    CHECK(naming.resource_types["RT_COLOR"] == "external_color");
    CHECK(naming.external_resources["RT_COLOR"] == "render_target_color");
    REQUIRE(naming.fbo_compositions.count("DepthPass_2_output_res") == 1u);
    CHECK(naming.fbo_compositions["DepthPass_2_output_res"].color == "RT_COLOR");
    CHECK(naming.fbo_compositions["DepthPass_2_output_res"].depth == "RT_COLOR");

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    REQUIRE(pipeline->pass_count() == 2u);

    termin::TcPassRef pass(pipeline->get_pass_at(1));
    CHECK(pass.type_name() == "DepthPass");
    tc_value input_res = tc_pass_inspect_get(pass.ptr(), "input_res");
    REQUIRE(input_res.type == TC_VALUE_STRING);
    CHECK(std::string(input_res.data.s) == "fbo_1");
    tc_value_free(&input_res);
    tc_value output_res = tc_pass_inspect_get(pass.ptr(), "output_res");
    REQUIRE(output_res.type == TC_VALUE_STRING);
    CHECK(std::string(output_res.data.s) == "DepthPass_2_output_res");
    tc_value_free(&output_res);

    tc_frame_graph* fg = tc_pipeline_get_frame_graph(pipeline->handle());
    REQUIRE(fg != nullptr);
    CHECK(tc_frame_graph_get_error(fg) == TC_FG_OK);

    bool found_fbo = false;
    bool found_external = false;
    for (size_t i = 0; i < pipeline->spec_count(); i++) {
        const ResourceSpec* spec = pipeline->get_spec_at(i);
        REQUIRE(spec != nullptr);
        if (spec->resource == "RT_COLOR") {
            found_external = true;
            CHECK(spec->resource_type == "external_color");
        }
        if (spec->resource == "fbo_1") {
            found_fbo = true;
            REQUIRE(spec->format.has_value());
            CHECK(*spec->format == "r32f");
        }
    }
    CHECK(found_fbo);
    CHECK(found_external);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler allows passes to write into render target input") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -420.0, "y": -80.0 },
    {
      "type": "FBO",
      "node_type": "resource",
      "x": -263.0,
      "y": -78.0,
      "params": { "format": "r32f", "size_mode": "fixed", "width": 1024, "height": 1024 }
    },
    { "type": "DepthPass", "x": 81.0, "y": -17.0 },
    { "type": "PipelineOutput", "node_type": "pipeline_output", "x": 409.0, "y": 40.0 }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 2, "to_socket": "input_res" },
    { "from_node": 0, "from_socket": "color", "to_node": 2, "to_socket": "output_res_target" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);

    tc_frame_graph* fg = tc_pipeline_get_frame_graph(pipeline->handle());
    REQUIRE(fg != nullptr);
    CHECK(tc_frame_graph_get_error(fg) == TC_FG_OK);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler asks pass metadata for inplace render target aliases") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "DepthPass", "x": 106.0, "y": -122.0 },
    { "type": "PipelineOutput", "node_type": "pipeline_output", "x": 409.0, "y": 40.0 }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "input_res" },
    { "from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.socket_names["1"]["input_res"] == "RT_COLOR");
    CHECK(naming.socket_names["1"]["output_res"] == "DepthPass_1_output_res");
    CHECK(naming.socket_names["2"]["color"] == "DepthPass_1_output_res");

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    REQUIRE(pipeline->pass_count() == 2u);
    REQUIRE(pipeline->spec_count() == 2u);
    bool found_external = false;
    bool found_output = false;
    for (const ResourceSpec& spec : pipeline->specs()) {
        if (spec.resource == "RT_COLOR") {
            found_external = true;
            CHECK(spec.resource_type == "external_color");
        }
        if (spec.resource == "DepthPass_1_output_res")
            found_output = true;
    }
    CHECK(found_external);
    CHECK(found_output);

    termin::TcPassRef pass(pipeline->get_pass_at(1));
    CHECK(pass.type_name() == "DepthPass");
    tc_value input_res = tc_pass_inspect_get(pass.ptr(), "input_res");
    REQUIRE(input_res.type == TC_VALUE_STRING);
    CHECK(std::string(input_res.data.s) == "RT_COLOR");
    tc_value_free(&input_res);
    tc_value output_res = tc_pass_inspect_get(pass.ptr(), "output_res");
    REQUIRE(output_res.type == TC_VALUE_STRING);
    CHECK(std::string(output_res.data.s) == "DepthPass_1_output_res");
    tc_value_free(&output_res);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler creates FBO attachment views for FboSplit") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "FBO Split", "node_type": "fbo_split", "x": 106.0, "y": -122.0 }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.socket_names["1"]["fbo"] == "RT_COLOR");
    CHECK(naming.socket_names["1"]["color"] == "RT_COLOR.color");
    CHECK(naming.socket_names["1"]["depth"] == "RT_COLOR.depth");
    CHECK(naming.resource_types["RT_COLOR.color"] == "color_texture");
    CHECK(naming.resource_types["RT_COLOR.depth"] == "depth_texture");
    REQUIRE(naming.resource_views.count("RT_COLOR.color") == 1u);
    CHECK(naming.resource_views["RT_COLOR.color"].parent == "RT_COLOR");
    CHECK(naming.resource_views["RT_COLOR.color"].attachment == termin::AttachmentKind::Color);
    REQUIRE(naming.resource_views.count("RT_COLOR.depth") == 1u);
    CHECK(naming.resource_views["RT_COLOR.depth"].parent == "RT_COLOR");
    CHECK(naming.resource_views["RT_COLOR.depth"].attachment == termin::AttachmentKind::Depth);
}

TEST_CASE("Graph compiler keeps FboJoin name and aliases it to parent FBO") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "FBO Split", "node_type": "fbo_split", "x": 106.0, "y": -122.0 },
    { "type": "FBO Join", "node_type": "fbo_join", "x": 306.0, "y": -122.0, "name": "JoinedFbo" },
    { "type": "PipelineOutput", "node_type": "pipeline_output", "x": 409.0, "y": 40.0 }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo" },
    { "from_node": 1, "from_socket": "color", "to_node": 2, "to_socket": "color" },
    { "from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "depth" },
    { "from_node": 2, "from_socket": "fbo", "to_node": 3, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.socket_names["2"]["fbo"] == "JoinedFbo");
    CHECK(naming.socket_names["3"]["color"] == "JoinedFbo");
    REQUIRE(naming.fbo_compositions.count("JoinedFbo") == 1u);
    CHECK(naming.fbo_compositions["JoinedFbo"].color == "RT_COLOR.color");
    CHECK(naming.fbo_compositions["JoinedFbo"].depth == "RT_COLOR.depth");

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    CHECK(pipeline->pass_count() == 3u);
    REQUIRE(pipeline->spec_count() == 1u);
    CHECK(pipeline->specs()[0].resource == "RT_COLOR");
    CHECK(pipeline->specs()[0].resource_type == "external_color");
    termin::TcPassRef join_pass(pipeline->get_pass_at(2));
    REQUIRE(join_pass.type_name() == "GraphAliasPass");
    const char* aliases[4];
    size_t alias_count = tc_pass_get_inplace_aliases(join_pass.ptr(), aliases, 2);
    REQUIRE(alias_count == 1u);
    CHECK(std::string(aliases[0]) == "RT_COLOR");
    CHECK(std::string(aliases[1]) == "JoinedFbo");
    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler resolves nested split join and target sockets in dependency order") {
    nos::trent data = nos::json::parse(R"JSON({
        "nodes": [
            {"type": "RenderTargetInput", "node_type": "render_target_input"},
            {"type": "FBO Split", "node_type": "fbo_split"},
            {"type": "FBO Join", "node_type": "fbo_join", "name": "Joined"},
            {"type": "FBO Split", "node_type": "fbo_split"},
            {"type": "DepthOnlyPass"},
            {"type": "FBO Join", "node_type": "fbo_join", "name": "Published"},
            {"type": "PipelineOutput", "node_type": "pipeline_output"}
        ],
        "connections": [
            {"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo"},
            {"from_node": 1, "from_socket": "color", "to_node": 2, "to_socket": "color"},
            {"from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "depth"},
            {"from_node": 2, "from_socket": "fbo", "to_node": 3, "to_socket": "fbo"},
            {"from_node": 3, "from_socket": "depth", "to_node": 4, "to_socket": "output_res_target"},
            {"from_node": 3, "from_socket": "color", "to_node": 5, "to_socket": "color"},
            {"from_node": 4, "from_socket": "output_res", "to_node": 5, "to_socket": "depth"},
            {"from_node": 5, "from_socket": "fbo", "to_node": 6, "to_socket": "color"}
        ]
    })JSON");

    auto check_bindings = [](const nos::trent& serialized, const char* pass_output) {
        tc::GraphData graph = tc::GraphData::from_trent(serialized);
        TcPipelineTemplate published = make_empty_pipeline_template("nested-split-join");
        auto* pipeline = tc::compile_graph(graph, published);
        REQUIRE(pipeline != nullptr);
        REQUIRE(pipeline->pass_count() == 6u);
        tc_pass* second_split = pipeline->get_pass_at(3);
        REQUIRE(std::string(tc_pass_type_name(second_split)) == "GraphAliasPass");
        const char* resources[4] = {};
        REQUIRE(tc_pass_get_reads(second_split, resources, 4) == 1u);
        CHECK(std::string(resources[0]) == "Joined");
        REQUIRE(tc_pass_get_inplace_aliases(second_split, resources, 2) == 2u);
        CHECK(std::string(resources[0]) == "Joined");
        CHECK(std::string(resources[1]) == "Joined.color");
        CHECK(std::string(resources[2]) == "Joined");
        CHECK(std::string(resources[3]) == "Joined.depth");

        tc_pass* depth = pipeline->get_pass_at(4);
        REQUIRE(std::string(tc_pass_type_name(depth)) == "DepthOnlyPass");
        REQUIRE(tc_pass_get_reads(depth, resources, 4) == 1u);
        CHECK(std::string(resources[0]) == "Joined.depth");
        REQUIRE(tc_pass_get_writes(depth, resources, 4) == 1u);
        CHECK(std::string(resources[0]) == pass_output);

        const auto& cache = pipeline->cache();
        CHECK(cache.fbo_compositions.at("Joined").color == "RT_COLOR.color");
        CHECK(cache.fbo_compositions.at("Joined").depth == "RT_COLOR.depth");
        CHECK(cache.resource_views.at("Joined.color").parent == "Joined");
        CHECK(cache.resource_views.at("Joined.depth").parent == "Joined");
        const auto& output_view = cache.resource_views.at(pass_output);
        CHECK(output_view.parent == "Joined");
        CHECK(output_view.attachment == termin::AttachmentKind::Depth);
        CHECK(cache.fbo_compositions.at("Published").color == "Joined.color");
        CHECK(cache.fbo_compositions.at("Published").depth == pass_output);
        const tc_pipeline_template* definition = published.get();
        REQUIRE(definition != nullptr);
        REQUIRE(definition->target_count == 1u);
        CHECK(std::string(definition->targets[0].export_name) == "Published");
        pipeline->destroy();
        delete pipeline;
    };
    check_bindings(data, "DepthOnlyPass_4_output_res");

    // Serialized edges address nodes by array index; remap them along with the nodes.
    auto& nodes = data["nodes"].as_list();
    std::reverse(nodes.begin(), nodes.end());
    auto& edges = data["connections"].as_list();
    std::reverse(edges.begin(), edges.end());
    const int last = static_cast<int>(nodes.size()) - 1;
    for (auto& edge : edges) {
        edge["from_node"] = last - static_cast<int>(edge["from_node"].as_numer());
        edge["to_node"] = last - static_cast<int>(edge["to_node"].as_numer());
    }
    check_bindings(data, "DepthOnlyPass_2_output_res");
}

TEST_CASE("Compiled ColorPass preserves composed attachments and writer boundaries through split markers") {
    const auto data = nos::json::parse(R"JSON({
        "nodes": [
            {"type": "RenderTargetInput", "node_type": "render_target_input"},
            {"type": "FBO Split", "node_type": "fbo_split"},
            {"type": "Depth Texture", "node_type": "resource", "name": "PrivateDepth"},
            {"type": "FBO Join", "node_type": "fbo_join", "name": "Joined"},
            {"type": "ColorPass", "x": 500},
            {"type": "FBO Split", "node_type": "fbo_split"},
            {"type": "DepthToColorPass"},
            {"type": "PipelineOutput", "node_type": "pipeline_output", "x": 500},
            {"type": "ColorToDepthPass", "x": 800},
            {"type": "FBO Join", "node_type": "fbo_join", "name": "Latest"}
        ],
        "viewport_frames": [
            {"viewport_name": "Shading", "x": 500, "y": 0, "width": 200, "height": 100},
            {"viewport_name": "Conversion", "x": 800, "y": 0, "width": 200, "height": 100}
        ],
        "connections": [
            {"from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo"},
            {"from_node": 1, "from_socket": "color", "to_node": 3, "to_socket": "color"},
            {"from_node": 2, "from_socket": "depth", "to_node": 3, "to_socket": "depth"},
            {"from_node": 3, "from_socket": "fbo", "to_node": 4, "to_socket": "input_res"},
            {"from_node": 4, "from_socket": "output_res", "to_node": 5, "to_socket": "fbo"},
            {"from_node": 5, "from_socket": "depth", "to_node": 6, "to_socket": "input_res"},
            {"from_node": 4, "from_socket": "output_res", "to_node": 7, "to_socket": "color"},
            {"from_node": 6, "from_socket": "output_res", "to_node": 8, "to_socket": "input_res"},
            {"from_node": 5, "from_socket": "color", "to_node": 9, "to_socket": "color"},
            {"from_node": 8, "from_socket": "output_res", "to_node": 9, "to_socket": "depth"}
        ]
    })JSON");
    auto graph = tc::GraphData::from_trent(data);
    auto* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline);
    auto* fg = tc_pipeline_get_frame_graph(pipeline->handle());
    REQUIRE(fg);
    REQUIRE(tc_frame_graph_get_error(fg) == TC_FG_OK);

    REQUIRE(pipeline->color_exports().size() == 1u);
    const auto& output = pipeline->color_exports().front().resource;
    CHECK(output == "ColorPass_4_output_res");
    const std::string depth_view = output + ".depth";
    termin::FrameGraphCapture capture, composed_capture;
    termin::FrameGraphCaptureRequest request{.resource = depth_view, .capture = &capture};
    termin::FrameGraphCaptureRequest composed{.resource = "Latest", .capture = &composed_capture};
    termin::FrameGraphCaptureRequest* captures[] = {&request, &composed};
    const auto schedule = termin::select_frame_graph_schedule(*pipeline, fg, captures);
    REQUIRE(schedule.valid);

    const auto& sources = pipeline->cache().attachment_sources;
    for (const auto& fbo : {std::string{"Joined"}, output}) {
        CHECK(sources.at(fbo).color.name == "RT_COLOR");
        CHECK(sources.at(fbo).color.storage == termin::AttachmentStorage::ViewportOutput);
        CHECK(sources.at(fbo).depth.name == "PrivateDepth");
        CHECK(sources.at(fbo).depth.storage == termin::AttachmentStorage::Resource);
    }
    CHECK(sources.at(depth_view).depth_view);
    CHECK(sources.at(depth_view).color.name.empty());
    CHECK(sources.at(depth_view).depth.name == "PrivateDepth");
    const size_t writer = tc_frame_graph_writer_index(fg, output.c_str());
    const size_t consumer = tc_frame_graph_writer_index(fg, "DepthToColorPass_6_output_res");
    const size_t last_depth_writer = tc_frame_graph_writer_index(fg, "ColorToDepthPass_8_output_res");
    REQUIRE(writer != SIZE_MAX);
    REQUIRE(consumer != SIZE_MAX);
    REQUIRE(last_depth_writer != SIZE_MAX);
    CHECK(termin::TcPassRef(tc_frame_graph_schedule_at(fg, writer)).viewport_name() == "Shading");
    CHECK(termin::TcPassRef(tc_frame_graph_schedule_at(fg, last_depth_writer)).viewport_name() == "Conversion");
    const auto end = schedule.order.begin() + schedule.count;
    const auto writer_position = std::find(schedule.order.begin(), end, writer);
    const auto consumer_position = std::find(schedule.order.begin(), end, consumer);
    REQUIRE(consumer_position != end);
    CHECK(writer_position < consumer_position);
    REQUIRE(schedule.capture_writers.size() == 2u);
    CHECK(schedule.capture_writers[0] == writer);
    CHECK(schedule.capture_writers[1] == last_depth_writer);
    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler supports DepthOnlyPass depth texture output") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "FBO Split", "node_type": "fbo_split", "x": 0.0, "y": -122.0 },
    { "type": "DepthOnlyPass", "x": 220.0, "y": -122.0 },
    { "type": "FBO Join", "node_type": "fbo_join", "x": 440.0, "y": -122.0 }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo" },
    { "from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "output_res_target" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "depth" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.socket_names["2"]["output_res"] == "DepthOnlyPass_2_output_res");
    REQUIRE(naming.resource_views.count("DepthOnlyPass_2_output_res") == 1u);
    CHECK(naming.resource_views["DepthOnlyPass_2_output_res"].parent == "RT_COLOR");
    CHECK(naming.resource_views["DepthOnlyPass_2_output_res"].attachment == termin::AttachmentKind::Depth);
    CHECK(naming.resource_types[naming.socket_names["2"]["output_res"]] == "depth_texture");
    CHECK(naming.socket_names["3"]["depth"] == naming.socket_names["2"]["output_res"]);

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    REQUIRE(pipeline->pass_count() == 4u);

    termin::TcPassRef pass(pipeline->get_pass_at(2));
    CHECK(pass.type_name() == "DepthOnlyPass");

    ResourceSpec pass_specs[4];
    size_t pass_spec_count = tc_pass_get_resource_specs(pass.ptr(), pass_specs, 4);
    REQUIRE(pass_spec_count == 1u);
    CHECK(pass_specs[0].resource == naming.socket_names["2"]["output_res"]);
    CHECK(pass_specs[0].resource_type == "depth_texture");

    // Only depth comes from the render target. The join owns a separate color input.
    const char* join_aliases[2];
    CHECK(tc_pass_get_inplace_aliases(pipeline->get_pass_at(3), join_aliases, 1) == 0u);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler supports explicit depth color conversion passes") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "FBO Split", "node_type": "fbo_split", "x": 0.0, "y": -122.0 },
    { "type": "DepthToColorPass", "x": 220.0, "y": -122.0 },
    { "type": "ColorToDepthPass", "x": 440.0, "y": -122.0 },
    { "type": "FBO Join", "node_type": "fbo_join", "x": 660.0, "y": -122.0, "name": "ConvertedFbo" }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "fbo" },
    { "from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "input_res" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "input_res" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 4, "to_socket": "color" },
    { "from_node": 3, "from_socket": "output_res", "to_node": 4, "to_socket": "depth" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.resource_types[naming.socket_names["2"]["output_res"]] == "color_texture");
    CHECK(naming.resource_types[naming.socket_names["3"]["output_res"]] == "depth_texture");
    REQUIRE(naming.fbo_compositions.count("ConvertedFbo") == 1u);
    CHECK(naming.fbo_compositions["ConvertedFbo"].color == naming.socket_names["2"]["output_res"]);
    CHECK(naming.fbo_compositions["ConvertedFbo"].depth == naming.socket_names["3"]["output_res"]);

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    REQUIRE(pipeline->pass_count() == 5u);

    termin::TcPassRef pass0(pipeline->get_pass_at(2));
    termin::TcPassRef pass1(pipeline->get_pass_at(3));
    CHECK(pass0.type_name() == "DepthToColorPass");
    CHECK(pass1.type_name() == "ColorToDepthPass");

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler supports standalone texture resource nodes") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "Color Texture", "node_type": "resource", "name": "ScratchColor" },
    { "type": "Depth Texture", "node_type": "resource", "name": "ScratchDepth" },
    { "type": "ColorToDepthPass", "x": 220.0, "y": -122.0 },
    { "type": "DepthToColorPass", "x": 440.0, "y": -122.0 }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 2, "to_socket": "input_res" },
    { "from_node": 1, "from_socket": "depth", "to_node": 2, "to_socket": "output_res_target" },
    { "from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "input_res" },
    { "from_node": 0, "from_socket": "color", "to_node": 3, "to_socket": "output_res_target" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    CHECK(naming.socket_names["0"]["color"] == "ScratchColor");
    CHECK(naming.resource_types["ScratchColor"] == "color_texture");
    CHECK(naming.socket_names["1"]["depth"] == "ScratchDepth");
    CHECK(naming.resource_types["ScratchDepth"] == "depth_texture");
    CHECK(naming.socket_names["2"]["output_res"] == "ColorToDepthPass_2_output_res");
    CHECK(naming.socket_names["3"]["output_res"] == "DepthToColorPass_3_output_res");
    REQUIRE(naming.resource_views.count("ColorToDepthPass_2_output_res") == 1u);
    CHECK(naming.resource_views["ColorToDepthPass_2_output_res"].parent == "ScratchDepth");
    CHECK(naming.resource_views["ColorToDepthPass_2_output_res"].attachment == termin::AttachmentKind::Depth);
    REQUIRE(naming.resource_views.count("DepthToColorPass_3_output_res") == 1u);
    CHECK(naming.resource_views["DepthToColorPass_3_output_res"].parent == "ScratchColor");
    CHECK(naming.resource_views["DepthToColorPass_3_output_res"].attachment == termin::AttachmentKind::Color);

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    REQUIRE(pipeline->pass_count() == 2u);

    bool saw_color_spec = false;
    bool saw_depth_spec = false;
    for (const auto& spec : pipeline->specs()) {
        if (spec.resource == "ScratchColor") {
            saw_color_spec = true;
            CHECK(spec.resource_type == "color_texture");
        }
        if (spec.resource == "ScratchDepth") {
            saw_depth_spec = true;
            CHECK(spec.resource_type == "depth_texture");
        }
    }
    CHECK(saw_color_spec);
    CHECK(saw_depth_spec);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler creates typed temporary texture resources for empty inputs") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "ColorToDepthPass", "x": 220.0, "y": -122.0 }
  ],
  "connections": [],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    REQUIRE(naming.socket_names["0"].count("input_res") == 1u);
    const std::string input_name = naming.socket_names["0"]["input_res"];
    CHECK(naming.resource_types[input_name] == "color_texture");
    CHECK(naming.resource_types[naming.socket_names["0"]["output_res"]] == "depth_texture");

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);

    bool saw_input_spec = false;
    bool saw_output_spec = false;
    for (const auto& spec : pipeline->specs()) {
        if (spec.resource == input_name) {
            saw_input_spec = true;
            CHECK(spec.resource_type == "color_texture");
        }
        if (spec.resource == naming.socket_names["0"]["output_res"]) {
            saw_output_spec = true;
            CHECK(spec.resource_type == "depth_texture");
        }
    }
    CHECK(saw_input_spec);
    CHECK(saw_output_spec);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler rejects direct resource type conversion without split or join") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "RenderTargetInput", "node_type": "render_target_input", "x": -204.0, "y": -16.0 },
    { "type": "FBO Join", "node_type": "fbo_join", "x": 306.0, "y": -122.0, "name": "JoinedFbo" }
  ],
  "connections": [
    { "from_node": 0, "from_socket": "color", "to_node": 1, "to_socket": "depth" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);

    bool threw = false;
    try {
        termin::RenderPipeline* pipeline = tc::compile_graph(graph);
        if (pipeline) {
            pipeline->destroy();
            delete pipeline;
        }
    } catch (const tc::GraphCompileError&) {
        threw = true;
    }
    REQUIRE(threw);
}

TEST_CASE("Graph compiler preserves explicit XR multiview execution and layered resources") {
    const char* json = R"JSON(
{
  "name": "xr_pipeline",
  "execution_model": "xr_multiview",
  "nodes": [
    {
      "type": "Multiview FBO",
      "node_type": "resource",
      "name": "stereo_color",
      "params": {
        "resource_type": "multiview_fbo",
        "format": "rgba16f",
        "samples": 4,
        "array_layers": 2,
        "clear_color": true,
        "clear_color_r": 0.125,
        "clear_color_g": 0.25,
        "clear_color_b": 0.5,
        "clear_color_a": 0.75,
        "clear_depth": true,
        "clear_depth_value": 0.375,
        "has_color": true,
        "has_depth": false
      }
    }
  ],
  "connections": [],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    CHECK(graph.execution_model == "xr_multiview");

    TcPipelineTemplate published = make_empty_pipeline_template("xr-multiview-graph");
    termin::RenderPipeline* pipeline = tc::compile_graph(graph, published);
    REQUIRE(pipeline != nullptr);
    const tc_pipeline_template* pipeline_template = tc_pipeline_template_get(pipeline->template_handle());
    REQUIRE(pipeline_template != nullptr);
    CHECK(pipeline_template->execution_model == TC_PIPELINE_EXECUTION_XR_MULTIVIEW);

    bool found = false;
    for (const auto& spec : pipeline->specs()) {
        if (spec.resource != "stereo_color")
            continue;
        found = true;
        CHECK(spec.resource_type == "multiview_fbo");
        CHECK(spec.samples == 4);
        CHECK(spec.array_layers == 2);
        REQUIRE(spec.has_color.has_value());
        CHECK(*spec.has_color);
        REQUIRE(spec.has_depth.has_value());
        CHECK_FALSE(*spec.has_depth);
        REQUIRE(spec.clear_color.has_value());
        CHECK(spec.clear_color->r == guard::Approx(0.125f));
        CHECK(spec.clear_color->g == guard::Approx(0.25f));
        CHECK(spec.clear_color->b == guard::Approx(0.5f));
        CHECK(spec.clear_color->a == guard::Approx(0.75f));
        REQUIRE(spec.clear_depth.has_value());
        CHECK(*spec.clear_depth == guard::Approx(0.375f));
    }
    CHECK(found);
    REQUIRE(pipeline_template->resource_count == 1u);
    CHECK((pipeline_template->resources[0].flags & TC_PIPELINE_RESOURCE_COLOR_PRESENT) != 0);
    CHECK((pipeline_template->resources[0].flags & TC_PIPELINE_RESOURCE_COLOR_ENABLED) != 0);
    CHECK((pipeline_template->resources[0].flags & TC_PIPELINE_RESOURCE_DEPTH_PRESENT) != 0);
    CHECK((pipeline_template->resources[0].flags & TC_PIPELINE_RESOURCE_DEPTH_ENABLED) == 0);
    CHECK((pipeline_template->resources[0].initialization_flags & TC_PIPELINE_RESOURCE_CLEAR_COLOR_PRESENT) != 0);
    CHECK((pipeline_template->resources[0].initialization_flags & TC_PIPELINE_RESOURCE_CLEAR_DEPTH_PRESENT) != 0);
    CHECK(pipeline_template->resources[0].clear_color[2] == guard::Approx(0.5f));
    CHECK(pipeline_template->resources[0].clear_depth == guard::Approx(0.375f));

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler rejects mono and XR multiview socket mixing") {
    const char* json = R"JSON(
{
  "name": "mixed_pipeline",
  "execution_model": "xr_multiview",
  "nodes": [
    {"type": "XR Multiview Target", "node_type": "external_xr_multiview_fbo"},
    {"type": "PipelineOutput", "node_type": "pipeline_output"}
  ],
  "connections": [
    {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "color"}
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    CHECK_THROWS_AS(tc::compile_graph(graph), tc::GraphCompileError);
}

TEST_CASE("Graph compiler allows external XR target where a multiview FBO is required") {
    const char* json = R"JSON(
{
  "name": "xr_direct_resolve",
  "execution_model": "xr_multiview",
  "nodes": [
    {
      "type": "Multiview FBO",
      "node_type": "resource",
      "name": "msaa_color",
      "params": {
        "resource_type": "multiview_fbo",
        "format": "render_target",
        "samples": 4,
        "array_layers": 2
      }
    },
    {"type": "MultiviewResolvePass", "name": "Resolve"},
    {"type": "XR Multiview Target", "node_type": "external_xr_multiview_fbo"}
  ],
  "connections": [
    {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
    {"from_node": 2, "from_socket": "fbo", "to_node": 1, "to_socket": "output_res_target"}
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);

    bool found_external_target = false;
    for (const auto& spec : pipeline->specs()) {
        if (spec.resource == "XR_MULTIVIEW_TARGET") {
            found_external_target = true;
            CHECK(spec.resource_type == "external_xr_multiview_fbo");
        }
    }
    CHECK(found_external_target);

    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Template dependencies are ordered by name within each pass and access mode") {
    RenderPipeline pipeline("dependency-order");
    pipeline.add_pass((new termin::GraphAliasPass({"Zulu", "Beta"}, {"Two", "One"}))->tc_pass_ptr());
    pipeline.add_pass((new termin::GraphAliasPass({"Two", "One"}, {"Alpha"}))->tc_pass_ptr());
    auto published = make_empty_pipeline_template("dependency-order");
    REQUIRE(tc::publish_pipeline_template(pipeline, published));
    const auto* definition = published.get();
    REQUIRE(definition != nullptr);
    std::vector<std::string> names;
    for (uint32_t i = 0; i < definition->dependency_count; ++i)
        names.emplace_back(definition->dependencies[i].resource);
    CHECK(names == (std::vector<std::string>{"Beta", "Zulu", "One", "Two", "One", "Two", "Alpha"}));
    pipeline.destroy();
}

TEST_CASE("A layered headset output keeps the entire render chain in both graph representations") {
    const auto source = nos::json::parse(R"JSON({
        "name": "headset_schedule",
        "execution_model": "xr_multiview",
        "nodes": [
            {
                "type": "Multiview FBO", "name": "stereo", "node_type": "resource",
                "params": {"resource_type": "multiview_fbo", "format": "render_target",
                           "samples": 4, "array_layers": 2, "has_color": true, "has_depth": true}
            },
            {"type": "MultiviewColorPass", "name": "Opaque"},
            {"type": "MultiviewColorPass", "name": "Transparent", "params": {"phase_mark": "transparent"}},
            {"type": "MultiviewResolvePass", "name": "Resolve"},
            {"type": "XR Multiview Target", "node_type": "external_xr_multiview_fbo",
             "name": "Swapchain", "params": {"slot": "HeadsetColor"}}
        ],
        "connections": [
            {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
            {"from_node": 1, "from_socket": "output_res", "to_node": 2, "to_socket": "input_res"},
            {"from_node": 2, "from_socket": "output_res", "to_node": 3, "to_socket": "input_res"},
            {"from_node": 4, "from_socket": "fbo", "to_node": 3, "to_socket": "output_res_target"}
        ]
    })JSON");
    auto graph = tc::GraphData::from_trent(source);
    auto check = [](RenderPipeline& pipeline) {
        auto* fg = tc_pipeline_get_frame_graph(pipeline.handle());
        REQUIRE(fg != nullptr);
        const auto schedule = termin::select_frame_graph_schedule(pipeline, fg);
        REQUIRE(schedule.valid);
        CHECK(schedule.count == 4u);
        CHECK(schedule.resources.contains("HeadsetColor"));
        bool resolved = false;
        for (auto index : schedule.indices()) {
            const auto* pass = tc_frame_graph_schedule_at(fg, index);
            if (std::string_view(pass->pass_name) == "Resolve") {
                resolved = true;
                CHECK(schedule.reasons[index] == termin::FrameGraphPassReason::ExternalOutput);
            }
        }
        CHECK(resolved);
        const auto& output = pipeline.cache().attachment_sources.at("HeadsetColor");
        CHECK(output.color.storage == termin::AttachmentStorage::ViewportOutput);
        CHECK(output.depth.name.empty());
    };
    TcPipelineTemplate published = make_empty_pipeline_template("headset-schedule");
    auto* compiled = tc::compile_graph(graph, published);
    REQUIRE(compiled != nullptr);
    check(*compiled);
    compiled->destroy();
    delete compiled;

    RenderPipeline loaded(published);
    check(loaded);
    loaded.destroy();
}

TEST_CASE("Graph compiler publishes PipelineOutput as metadata without an OUTPUT pass") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "PipelineOutput", "x": 409.0, "y": 40.0, "node_type": "pipeline_output" },
    {
      "type": "External RT",
      "x": 49.0,
      "y": 21.0,
      "node_type": "external_rt",
      "params": { "slot": "fov_input" }
    }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 0, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    REQUIRE(naming.socket_names.count("1") == 1u);
    REQUIRE(naming.socket_names["1"].count("fbo") == 1u);
    CHECK(naming.socket_names["1"]["fbo"] == "fov_input");

    termin::RenderPipeline* pipeline = tc::compile_graph(graph);
    REQUIRE(pipeline != nullptr);
    CHECK(pipeline->pass_count() == 0u);
    REQUIRE(pipeline->color_exports().size() == 1u);
    CHECK(pipeline->color_exports()[0].resource == "fov_input");
    CHECK(pipeline->color_exports()[0].content == termin::ColorContent::DisplayLinear);

    pipeline->destroy();
    delete pipeline;

    TcPipelineTemplate published = make_empty_pipeline_template("color-export-graph");
    pipeline = tc::compile_graph(graph, published);
    REQUIRE(pipeline != nullptr);
    const tc_pipeline_template* definition = tc_pipeline_template_get(pipeline->template_handle());
    REQUIRE(definition != nullptr);
    REQUIRE(definition->target_count == 1u);
    CHECK(std::string(definition->targets[0].export_name) == "fov_input");
    CHECK(definition->targets[0].color_content == TC_COLOR_CONTENT_DISPLAY_LINEAR);
    CHECK(pipeline->pass_count() == 0u);
    pipeline->destroy();
    delete pipeline;
}

TEST_CASE("Graph compiler rejects missing and ambiguous PipelineOutput exports") {
    const char* missing_input = R"JSON(
{
  "name": "missing_export_input",
  "nodes": [
    {"type": "PipelineOutput", "node_type": "pipeline_output"}
  ],
  "connections": [],
  "viewport_frames": []
}
)JSON";
    CHECK_THROWS_AS(tc::compile_graph(nos::json::parse(missing_input)), tc::GraphCompileError);

    const char* ambiguous = R"JSON(
{
  "name": "ambiguous_export",
  "nodes": [
    {"type": "External RT", "node_type": "external_rt", "params": {"slot": "color"}},
    {"type": "PipelineOutput", "node_type": "pipeline_output"},
    {"type": "PipelineOutput", "node_type": "pipeline_output"}
  ],
  "connections": [
    {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "color"},
    {"from_node": 0, "from_socket": "fbo", "to_node": 2, "to_socket": "color"}
  ],
  "viewport_frames": []
}
)JSON";
    CHECK_THROWS_AS(tc::compile_graph(nos::json::parse(ambiguous)), tc::GraphCompileError);
}

TEST_CASE("Graph compiler prefers External RT slot over display name") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "PipelineOutput", "x": 409.0, "y": 40.0, "node_type": "pipeline_output" },
    {
      "type": "External RT",
      "x": 49.0,
      "y": 21.0,
      "node_type": "external_rt",
      "name": "External",
      "params": { "slot": "repeatTex" }
    }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 0, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    REQUIRE(naming.socket_names.count("1") == 1u);
    REQUIRE(naming.socket_names["1"].count("fbo") == 1u);
    CHECK(naming.socket_names["1"]["fbo"] == "repeatTex");
}

TEST_CASE("Graph compiler uses unnamed slot for External RT without name") {
    const char* json = R"JSON(
{
  "name": "graph_pipeline",
  "nodes": [
    { "type": "PipelineOutput", "x": 409.0, "y": 40.0, "node_type": "pipeline_output" },
    {
      "type": "External RT",
      "x": 49.0,
      "y": 21.0,
      "node_type": "external_rt",
      "params": { "slot": "" }
    }
  ],
  "connections": [
    { "from_node": 1, "from_socket": "fbo", "to_node": 0, "to_socket": "color" }
  ],
  "viewport_frames": []
}
)JSON";

    nos::trent data = nos::json::parse(json);
    tc::GraphData graph = tc::GraphData::from_trent(data);
    tc::ResourceNaming naming = tc::assign_resource_names(graph);

    REQUIRE(naming.socket_names.count("1") == 1u);
    REQUIRE(naming.socket_names["1"].count("fbo") == 1u);
    CHECK(naming.socket_names["1"]["fbo"] == "unnamed");
}
