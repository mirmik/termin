using System;
using System.Runtime.InteropServices;

namespace Termin.Native;

public enum TcShaderLanguage : uint { Glsl, Slang, Hlsl }
public enum TcShaderArtifactPolicy : uint { Optional, Required }

/// <summary>Source strings and optional stage entry points matching tc_shader_source_desc.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcShaderSources
{
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? Vertex;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string Fragment;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? Geometry;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? Name;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? SourcePath;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? VertexEntry;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? FragmentEntry;
    [MarshalAs(UnmanagedType.LPUTF8Str)] public string? GeometryEntry;
}

/// <summary>Linear RGBA matching tc_linear_color.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct TcLinearColor
{
    public readonly float R, G, B, A;

    public TcLinearColor(float r, float g, float b, float a)
    {
        R = r;
        G = g;
        B = b;
        A = a;
    }
}

/// <summary>
/// P/Invoke declarations for native runtime lifecycle APIs.
/// </summary>
public static class TerminCore
{
    const string DLL = "termin_bootstrap";
    const string BASE_DLL = "termin_base";
    const string SCENE_DLL = "termin_scene";
    const string MESH_DLL = NativeLibraryNames.Mesh;
    const string GRAPHICS_DLL = NativeLibraryNames.Graphics;
    const string TGFX2_DLL = NativeLibraryNames.Graphics2;
    const string RENDER_DLL = "termin_render";
    const string INPUT_DLL = "termin_input";
    const string DISPLAY_DLL = "termin_display";
    const string INSPECT_DLL = "termin_inspect";
    const string COLLISION_DLL = NativeLibraryNames.Collision;

    // ========================================================================
    // Library Initialization
    // ========================================================================

    [DllImport(DLL, EntryPoint = "tc_init")]
    private static extern void InitNative();

    public static void Init()
    {
        NativeRuntimeSearchPath.Configure();
        ShaderRuntime.ConfigureFromAssemblyDirectory();
        InitNative();
    }

    /// <summary>
    /// Full native runtime bootstrap: core registries, inspect adapters,
    /// built-in components and passes, and scene extensions. Call this instead
    /// of Init() for scene/rendering clients.
    /// </summary>
    [DllImport(DLL, EntryPoint = "tc_bootstrap_runtime")]
    private static extern void InitFullNative();

    public static void InitFull()
    {
        NativeRuntimeSearchPath.Configure();
        ShaderRuntime.ConfigureFromAssemblyDirectory();
        InitFullNative();
    }

    [DllImport(DLL, EntryPoint = "tc_shutdown")]
    public static extern void Shutdown();

    // ========================================================================
    // tgfx2 interop
    // ========================================================================

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_register_external_gl_texture")]
    public static extern uint Tgfx2RegisterExternalGlTexture(
        uint glTextureId,
        uint width,
        uint height,
        int format,
        uint usage);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_destroy_texture_handle")]
    public static extern void Tgfx2DestroyTextureHandle(uint handleId);

    [DllImport(
        TGFX2_DLL,
        EntryPoint = "tgfx2_interop_register_builtin_shader",
        CharSet = CharSet.Ansi)]
    public static extern TcShaderHandle Tgfx2RegisterBuiltinShader(string shaderUuid);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_get_graphics_domain_key")]
    public static extern nuint Tgfx2GetGraphicsDomainKey();

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_blit_texture")]
    public static extern void Tgfx2BlitTexture(
        uint srcHandleId,
        uint dstHandleId,
        int width,
        int height);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_create_d3d11_swapchain")]
    public static extern IntPtr Tgfx2CreateD3D11Swapchain(
        IntPtr hwnd,
        uint width,
        uint height);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_destroy_d3d11_swapchain")]
    public static extern void Tgfx2DestroyD3D11Swapchain(IntPtr swapchain);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_resize_d3d11_swapchain")]
    public static extern int Tgfx2ResizeD3D11Swapchain(
        IntPtr swapchain,
        uint width,
        uint height);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_present_d3d11_swapchain")]
    public static extern int Tgfx2PresentD3D11Swapchain(
        IntPtr swapchain,
        uint sourceHandleId,
        uint syncInterval);

    // ========================================================================
    // D3D11 D3DImage presentation bridge
    // ========================================================================

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_create_d3d11_d3dimage_bridge")]
    public static extern IntPtr Tgfx2CreateD3D11D3DImageBridge(
        uint width,
        uint height);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_destroy_d3d11_d3dimage_bridge")]
    public static extern void Tgfx2DestroyD3D11D3DImageBridge(IntPtr bridge);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_resize_d3d11_d3dimage_bridge")]
    public static extern int Tgfx2ResizeD3D11D3DImageBridge(
        IntPtr bridge,
        uint width,
        uint height);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_present_d3d11_d3dimage_bridge")]
    public static extern int Tgfx2PresentD3D11D3DImageBridge(
        IntPtr bridge,
        uint sourceHandleId);

    [DllImport(TGFX2_DLL, EntryPoint = "tgfx2_interop_get_d3d11_d3dimage_surface")]
    public static extern IntPtr Tgfx2GetD3D11D3DImageSurface(IntPtr bridge);

    // ========================================================================
    // Scene (handle-based API)
    // ========================================================================

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_new")]
    public static extern TcSceneHandle SceneNew();

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_new_named", CharSet = CharSet.Ansi)]
    public static extern TcSceneHandle SceneNewNamed(string name);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_free")]
    public static extern void SceneFree(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_alive")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool SceneAlive(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_get_mode")]
    public static extern SceneMode SceneGetMode(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_set_mode")]
    public static extern void SceneSetMode(TcSceneHandle scene, SceneMode mode);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_is_active")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool SceneIsActive(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_is_playing")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool SceneIsPlaying(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_update")]
    public static extern void SceneUpdate(TcSceneHandle scene, double dt);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_editor_update")]
    public static extern void SceneEditorUpdate(TcSceneHandle scene, double dt);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_entity_pool")]
    public static extern IntPtr SceneEntityPool(TcSceneHandle scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_scene_entity_count")]
    public static extern nuint SceneEntityCount(TcSceneHandle scene);

    // EntityPool lifecycle (for standalone pools)
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_create")]
    public static extern IntPtr EntityPoolCreate(nuint initialCapacity);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_destroy")]
    public static extern void EntityPoolDestroy(IntPtr pool);

    // EntityPool registry (for C++ components to find Entity)
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_registry_register")]
    public static extern TcEntityPoolHandle EntityPoolRegistryRegister(IntPtr pool);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_registry_create")]
    public static extern TcEntityPoolHandle EntityPoolRegistryCreate(nuint initialCapacity);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_registry_get")]
    public static extern IntPtr EntityPoolRegistryGet(TcEntityPoolHandle pool);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_registry_find")]
    public static extern TcEntityPoolHandle EntityPoolRegistryFind(IntPtr pool);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_registry_destroy")]
    public static extern void EntityPoolRegistryDestroy(TcEntityPoolHandle pool);

    // ========================================================================
    // Entity Pool
    // ========================================================================

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_alloc", CharSet = CharSet.Ansi)]
    public static extern TcEntityId EntityPoolAlloc(IntPtr pool, string name);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_alloc_with_uuid", CharSet = CharSet.Ansi)]
    public static extern TcEntityId EntityPoolAllocWithUuid(IntPtr pool, string name, string uuid);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_free")]
    public static extern void EntityPoolFree(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_alive")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool EntityPoolAlive(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_count")]
    public static extern nuint EntityPoolCount(IntPtr pool);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_capacity")]
    public static extern nuint EntityPoolCapacity(IntPtr pool);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_id_at")]
    public static extern TcEntityId EntityPoolIdAt(IntPtr pool, uint index);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_name", CharSet = CharSet.Ansi)]
    public static extern IntPtr EntityPoolName(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_name", CharSet = CharSet.Ansi)]
    public static extern void EntityPoolSetName(IntPtr pool, TcEntityId id, string name);

    // Transform
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_get_local_position")]
    public static extern void EntityPoolGetLocalPosition(IntPtr pool, TcEntityId id, double[] xyz);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_local_position")]
    public static extern void EntityPoolSetLocalPosition(IntPtr pool, TcEntityId id, double[] xyz);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_get_local_rotation")]
    public static extern void EntityPoolGetLocalRotation(IntPtr pool, TcEntityId id, double[] xyzw);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_local_rotation")]
    public static extern void EntityPoolSetLocalRotation(IntPtr pool, TcEntityId id, double[] xyzw);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_get_local_scale")]
    public static extern void EntityPoolGetLocalScale(IntPtr pool, TcEntityId id, double[] xyz);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_local_scale")]
    public static extern void EntityPoolSetLocalScale(IntPtr pool, TcEntityId id, double[] xyz);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_get_world_matrix")]
    public static extern void EntityPoolGetWorldMatrix(IntPtr pool, TcEntityId id, double[] m16);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_update_transforms")]
    public static extern void EntityPoolUpdateTransforms(IntPtr pool);

    // Flags
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_visible")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool EntityPoolVisible(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_visible")]
    public static extern void EntityPoolSetVisible(IntPtr pool, TcEntityId id, [MarshalAs(UnmanagedType.U1)] bool v);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_enabled")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool EntityPoolEnabled(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_enabled")]
    public static extern void EntityPoolSetEnabled(IntPtr pool, TcEntityId id, [MarshalAs(UnmanagedType.U1)] bool v);

    // Hierarchy
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_parent")]
    public static extern TcEntityId EntityPoolParent(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_parent")]
    public static extern void EntityPoolSetParent(IntPtr pool, TcEntityId id, TcEntityId parent);

    // Layer
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_layer")]
    public static extern ulong EntityPoolLayer(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_set_layer")]
    public static extern void EntityPoolSetLayer(IntPtr pool, TcEntityId id, ulong layer);

    // Children
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_children_count")]
    public static extern nuint EntityPoolChildrenCount(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_child_at")]
    public static extern TcEntityId EntityPoolChildAt(IntPtr pool, TcEntityId id, nuint index);

    // Components
    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_component_count")]
    public static extern nuint EntityPoolComponentCount(IntPtr pool, TcEntityId id);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_component_at")]
    public static extern IntPtr EntityPoolComponentAt(IntPtr pool, TcEntityId id, nuint index);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_component_index")]
    internal static extern nuint EntityPoolComponentIndex(IntPtr pool, TcEntityId id, IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_remove_component")]
    public static extern void EntityPoolRemoveComponent(IntPtr pool, TcEntityId id, IntPtr component);

    // ========================================================================
    // Pipeline
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_pipeline_create", CharSet = CharSet.Ansi)]
    public static extern IntPtr PipelineCreate(string name);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pipeline_destroy")]
    public static extern void PipelineDestroy(IntPtr pipeline);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pipeline_add_pass")]
    public static extern void PipelineAddPass(IntPtr pipeline, IntPtr pass);

    // ========================================================================
    // Render
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_create")]
    public static extern IntPtr FboPoolCreate();

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_destroy")]
    public static extern void FboPoolDestroy(IntPtr pool);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_view_to_fbo")]
    public static extern void RenderViewToFbo(
        IntPtr pipeline,
        IntPtr fboPool,
        IntPtr targetFbo,
        int width,
        int height,
        IntPtr scene,
        IntPtr camera,
        IntPtr graphics,
        long contextKey
    );

    // ========================================================================
    // Render Target (tc_render_target) - handle-based API
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_new", CharSet = CharSet.Ansi)]
    public static extern TcRenderTargetHandle RenderTargetNew(string? name);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_free")]
    public static extern void RenderTargetFree(TcRenderTargetHandle renderTarget);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_alive")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool RenderTargetAlive(TcRenderTargetHandle renderTarget);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_set_scene")]
    public static extern void RenderTargetSetScene(TcRenderTargetHandle renderTarget, TcSceneHandle scene);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_set_camera")]
    public static extern void RenderTargetSetCamera(TcRenderTargetHandle renderTarget, IntPtr cameraComponent);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_set_pipeline")]
    public static extern void RenderTargetSetPipeline(TcRenderTargetHandle renderTarget, TcPipelineHandle pipeline);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_set_dynamic_resolution")]
    public static extern void RenderTargetSetDynamicResolution(
        TcRenderTargetHandle renderTarget,
        [MarshalAs(UnmanagedType.U1)] bool dynamicResolution);

    [DllImport(RENDER_DLL, EntryPoint = "tc_render_target_set_enabled")]
    public static extern void RenderTargetSetEnabled(
        TcRenderTargetHandle renderTarget,
        [MarshalAs(UnmanagedType.U1)] bool enabled);

    // ========================================================================
    // Mesh Registry
    // ========================================================================

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_init")]
    public static extern void MeshInit();

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_shutdown")]
    public static extern void MeshShutdown();

    /// <summary>Returns a strong reference. Release it once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_create")]
    public static extern TcMeshHandle MeshCreate([MarshalAs(UnmanagedType.LPUTF8Str)] string? uuid);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_release")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MeshRelease(TcMeshHandle handle);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_acquire")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MeshAcquire(TcMeshHandle handle);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_set_data")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MeshSetData(
        TcMeshHandle mesh,
        IntPtr vertices,
        nuint vertexCount,
        ref TcVertexLayout layout,
        IntPtr indices,
        nuint indexCount,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? name
    );

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_get_info")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MeshGetInfo(TcMeshHandle handle, out TcMeshInfo info);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_compute_uuid", CharSet = CharSet.Ansi)]
    public static extern void MeshComputeUuid(
        IntPtr vertices, nuint vertexSize,
        IntPtr indices, nuint indexCount,
        [MarshalAs(UnmanagedType.LPStr)] System.Text.StringBuilder uuidOut
    );

    /// <summary>Weak lookup. MeshAcquire obtains an independent strong reference.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_find")]
    public static extern TcMeshHandle MeshFind([MarshalAs(UnmanagedType.LPUTF8Str)] string uuid);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_find_by_name")]
    public static extern TcMeshHandle MeshFindByName([MarshalAs(UnmanagedType.LPUTF8Str)] string name);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_count")]
    public static extern nuint MeshCount();

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_get_all_info")]
    private static extern IntPtr MeshGetAllInfo(out nuint count);

    [DllImport(MESH_DLL, EntryPoint = "tc_mesh_free_all_info")]
    private static extern void MeshFreeAllInfo(IntPtr ptr);

    /// <summary>
    /// Gets all mesh infos as a managed array. Caller does not need to free.
    /// </summary>
    public static unsafe TcMeshInfo[] GetAllMeshInfos()
    {
        var ptr = MeshGetAllInfo(out var count);
        if (ptr == IntPtr.Zero)
            return Array.Empty<TcMeshInfo>();

        try
        {
            return new ReadOnlySpan<TcMeshInfo>((void*)ptr, checked((int)count)).ToArray();
        }
        finally
        {
            MeshFreeAllInfo(ptr);
        }
    }

    // ========================================================================
    // Vertex Layout
    // ========================================================================

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_init")]
    public static extern void VertexLayoutInit(ref TcVertexLayout layout);

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_add", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool VertexLayoutAdd(
        ref TcVertexLayout layout,
        string name,
        byte size,
        TcAttribType type,
        byte location
    );

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_pos")]
    public static extern TcVertexLayout VertexLayoutPos();

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_pos_normal")]
    public static extern TcVertexLayout VertexLayoutPosNormal();

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_pos_normal_uv")]
    public static extern TcVertexLayout VertexLayoutPosNormalUv();

    [DllImport(MESH_DLL, EntryPoint = "tgfx_vertex_layout_pos_normal_uv_color")]
    public static extern TcVertexLayout VertexLayoutPosNormalUvColor();

    // ========================================================================
    // Shader Registry
    // ========================================================================

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_init")]
    public static extern void ShaderInit();

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_shutdown")]
    public static extern void ShaderShutdown();

    [StructLayout(LayoutKind.Sequential)]
    private struct ShaderCreateDesc
    {
        public TcShaderSources Sources;
        [MarshalAs(UnmanagedType.LPUTF8Str)] public string? Uuid;
        public TcShaderLanguage Language;
        public TcShaderArtifactPolicy ArtifactPolicy;
        public IntPtr SurfaceProducer;
        public IntPtr DeclaredContract;
    }

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_from_sources_desc", CallingConvention = CallingConvention.Cdecl)]
    private static extern TcShaderHandle ShaderFromSourcesNative(in ShaderCreateDesc descriptor);

    /// <summary>Publishes shader sources. Release each returned owner with ShaderRelease.</summary>
    public static TcShaderHandle ShaderFromSources(
        TcShaderSources sources, TcShaderLanguage language, TcShaderArtifactPolicy artifactPolicy, string? uuid = null)
    {
        var descriptor = new ShaderCreateDesc
        {
            Sources = sources, Uuid = uuid, Language = language, ArtifactPolicy = artifactPolicy
        };
        return ShaderFromSourcesNative(in descriptor);
    }

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_version", CallingConvention = CallingConvention.Cdecl)]
    public static extern uint ShaderVersion(TcShaderHandle handle);

    /// <summary>Keep the shader identity alive. Pair each success with ShaderRelease.</summary>
    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_acquire", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ShaderAcquire(TcShaderHandle handle);

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_shader_release_handle", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ShaderRelease(TcShaderHandle handle);

    // ========================================================================
    // Material Registry
    // ========================================================================

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_init")]
    public static extern void MaterialInit();

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_shutdown")]
    public static extern void MaterialShutdown();

    /// <summary>Creates a loaded material. Release the returned owner with MaterialRelease.</summary>
    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_create", CallingConvention = CallingConvention.Cdecl)]
    public static extern TcMaterialHandle MaterialCreate(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? uuid,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name);

    /// <summary>Retains the identity without loading it. Pair each success with MaterialRelease.</summary>
    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_declare", CallingConvention = CallingConvention.Cdecl)]
    public static extern TcMaterialHandle MaterialDeclare(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string uuid,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? name);

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_acquire", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MaterialAcquire(TcMaterialHandle handle);

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_release", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MaterialRelease(TcMaterialHandle handle);

    /// <summary>Checks the material registry and generation without dereferencing a stale handle.</summary>
    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_is_valid", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MaterialIsValid(TcMaterialHandle handle);

    [DllImport(GRAPHICS_DLL, EntryPoint = "tc_material_get_info", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool MaterialGetInfo(TcMaterialHandle handle, out TcMaterialInfo info);

    /// <summary>Publish one phase. Use MaterialEdit for several structural changes at once.</summary>
    public static bool MaterialAddPhase(TcMaterialHandle material, TcShaderHandle shader,
        string phaseMark = "opaque", int priority = 0, bool transparent = false)
    {
        using var edit = new MaterialEdit(material);
        return edit.AddPhase(shader, phaseMark, priority, transparent) && edit.Commit();
    }

    /// <summary>Update the shared material in place. The caller coordinates with rendering and edits.</summary>
    public static bool MaterialSetLinearColor(TcMaterialHandle material, string name, TcLinearColor value)
        => material.SetLinearColor(name, value);

    // ========================================================================
    // Component Registry
    // ========================================================================

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_registry_create", CharSet = CharSet.Ansi)]
    public static extern IntPtr ComponentRegistryCreate(string typeName);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_registry_has", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentRegistryHas(string typeName);

    [DllImport(SCENE_DLL, EntryPoint = "tc_entity_pool_add_component")]
    public static extern void EntityPoolAddComponent(IntPtr pool, TcEntityId id, IntPtr component);

    // ========================================================================
    // Component Properties (for ComponentRef)
    // ========================================================================

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_type_name")]
    public static extern IntPtr ComponentGetTypeName(IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_enabled")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentGetEnabled(IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_enabled")]
    public static extern void ComponentSetEnabled(IntPtr component, [MarshalAs(UnmanagedType.U1)] bool enabled);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_active_in_editor")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentGetActiveInEditor(IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_active_in_editor")]
    public static extern void ComponentSetActiveInEditor(IntPtr component, [MarshalAs(UnmanagedType.U1)] bool active);

    [DllImport(RENDER_DLL, EntryPoint = "tc_drawable_capability_get")]
    private static extern IntPtr DrawableCapabilityGet(IntPtr component);

    // Same predicate as the native inline tc_component_is_drawable.
    public static bool ComponentGetIsDrawable(IntPtr component) =>
        component != IntPtr.Zero && DrawableCapabilityGet(component) != IntPtr.Zero;

    [DllImport(INPUT_DLL, EntryPoint = "tc_component_get_is_input_handler")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentGetIsInputHandler(IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_kind")]
    public static extern int ComponentGetKind(IntPtr component);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_owner")]
    public static extern TcEntityHandle ComponentGetOwner(IntPtr component);

    // ========================================================================
    // Component Field Access (Inspect) - in termin_scene
    // ========================================================================

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_inspect_get", CharSet = CharSet.Ansi)]
    public static extern TcValue ComponentInspectGet(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_inspect_set", CharSet = CharSet.Ansi)]
    public static extern void ComponentInspectSet(IntPtr component, string path, TcValue value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_int", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldInt(IntPtr component, string path, long value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_float", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldFloat(IntPtr component, string path, float value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_double", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldDouble(IntPtr component, string path, double value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_bool", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldBool(IntPtr component, string path, [MarshalAs(UnmanagedType.U1)] bool value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_string", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldString(IntPtr component, string path, string value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_vec3", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldVec3(IntPtr component, string path, TcVec3 value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_vec3", CharSet = CharSet.Ansi)]
    public static extern void ComponentGetFieldVec3(IntPtr component, string path, out TcVec3 value);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_set_field_quat", CharSet = CharSet.Ansi)]
    public static extern void ComponentSetFieldQuat(IntPtr component, string path, TcQuat value, IntPtr scene);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_quat", CharSet = CharSet.Ansi)]
    public static extern void ComponentGetFieldQuat(IntPtr component, string path, out TcQuat value);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_int", CharSet = CharSet.Ansi)]
    public static extern long ComponentGetFieldInt(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_float", CharSet = CharSet.Ansi)]
    public static extern float ComponentGetFieldFloat(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_double", CharSet = CharSet.Ansi)]
    public static extern double ComponentGetFieldDouble(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_bool", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentGetFieldBool(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_string", CharSet = CharSet.Ansi)]
    public static extern IntPtr ComponentGetFieldString(IntPtr component, string path);

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_get_field_string_buffer", CharSet = CharSet.Ansi)]
    public static extern nuint ComponentGetFieldStringBuffer(
        IntPtr component,
        string path,
        [Out] byte[] buffer,
        nuint bufferSize);

    // ========================================================================
    // Pass Registry
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_registry_has", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool PassRegistryHas(string typeName);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_registry_create", CharSet = CharSet.Ansi)]
    public static extern IntPtr PassRegistryCreate(string typeName);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_registry_type_count")]
    public static extern nuint PassRegistryTypeCount();

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_registry_type_at")]
    public static extern IntPtr PassRegistryTypeAt(nuint index);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_set_name", CharSet = CharSet.Ansi)]
    public static extern void PassSetName(IntPtr pass, string name);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_set_enabled")]
    public static extern void PassSetEnabled(IntPtr pass, [MarshalAs(UnmanagedType.U1)] bool enabled);

    // ========================================================================
    // FBO Pool Extended
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_ensure", CharSet = CharSet.Ansi)]
    public static extern IntPtr FboPoolEnsure(
        IntPtr pool,
        string key,
        int width,
        int height,
        int samples,
        string? format
    );

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_get", CharSet = CharSet.Ansi)]
    public static extern IntPtr FboPoolGet(IntPtr pool, string key);

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_set", CharSet = CharSet.Ansi)]
    public static extern void FboPoolSet(IntPtr pool, string key, IntPtr fbo);

    [DllImport(RENDER_DLL, EntryPoint = "tc_fbo_pool_clear")]
    public static extern void FboPoolClear(IntPtr pool);

    // ========================================================================
    // tc_value - Tagged union for field values
    // ========================================================================

    [DllImport(BASE_DLL, EntryPoint = "tc_value_nil")]
    public static extern TcValue ValueNil();

    [DllImport(BASE_DLL, EntryPoint = "tc_value_bool")]
    public static extern TcValue ValueBool([MarshalAs(UnmanagedType.U1)] bool v);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_int")]
    public static extern TcValue ValueInt(long v);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_float")]
    public static extern TcValue ValueFloat(float v);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_double")]
    public static extern TcValue ValueDouble(double v);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_string", CharSet = CharSet.Ansi)]
    public static extern TcValue ValueString(string s);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_list_new")]
    public static extern TcValue ValueListNew();

    [DllImport(BASE_DLL, EntryPoint = "tc_value_dict_new")]
    public static extern TcValue ValueDictNew();

    [DllImport(BASE_DLL, EntryPoint = "tc_value_list_push")]
    public static extern void ValueListPush(ref TcValue list, TcValue item);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_dict_set", CharSet = CharSet.Ansi)]
    public static extern void ValueDictSet(ref TcValue dict, string key, TcValue item);

    [DllImport(BASE_DLL, EntryPoint = "tc_value_free")]
    public static extern void ValueFree(ref TcValue v);

    // ========================================================================
    // tc_inspect - Field inspection and access
    // ========================================================================

    [DllImport(INSPECT_DLL, EntryPoint = "tc_inspect_has_type", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool InspectHasType(string typeName);

    [DllImport(INSPECT_DLL, EntryPoint = "tc_inspect_field_count", CharSet = CharSet.Ansi)]
    public static extern nuint InspectFieldCount(string typeName);

    [DllImport(INSPECT_DLL, EntryPoint = "tc_inspect_get", CharSet = CharSet.Ansi)]
    public static extern TcValue InspectGet(IntPtr obj, string typeName, string path);

    [DllImport(INSPECT_DLL, EntryPoint = "tc_inspect_set", CharSet = CharSet.Ansi)]
    public static extern void InspectSet(IntPtr obj, string typeName, string path, TcValue value, IntPtr scene);

    // ========================================================================
    // Pass field inspection (via tc_pass*)
    // ========================================================================

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_inspect_get", CharSet = CharSet.Ansi)]
    public static extern TcValue PassInspectGet(IntPtr pass, string path);

    [DllImport(RENDER_DLL, EntryPoint = "tc_pass_inspect_set", CharSet = CharSet.Ansi)]
    public static extern void PassInspectSet(IntPtr pass, string path, TcValue value, IntPtr scene);

    // ========================================================================
    // C# Owner Ref — P/Invoke for SWIG-generated helpers in termin_wrap.cpp
    // ========================================================================

    [DllImport("termin", EntryPoint = "CSharp_csharp_owner_ref_init_v2", CallingConvention = CallingConvention.StdCall)]
    internal static extern void OwnerRefInit(IntPtr retainFn, IntPtr releaseFn);

    [DllImport("termin", EntryPoint = "CSharp_csharp_component_setup_owner_ref", CallingConvention = CallingConvention.StdCall)]
    internal static extern void ComponentSetupOwnerRef(IntPtr tcComponent, IntPtr gcHandle);

    [DllImport("termin", EntryPoint = "CSharp_csharp_pass_setup_owner_ref", CallingConvention = CallingConvention.StdCall)]
    internal static extern void PassSetupOwnerRef(IntPtr tcPass, IntPtr gcHandle);

    // ========================================================================
    // Render Surface (tc_render_surface)
    // ========================================================================

    // VTable function pointer delegates
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate void RenderSurfaceGetSizeDelegate(IntPtr surface, out int width, out int height);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.I1)]
    public delegate bool RenderSurfaceResizeDelegate(IntPtr surface, int width, int height);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate uint RenderSurfaceGetColorTextureIdDelegate(IntPtr surface);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate nuint RenderSurfaceGetGraphicsDomainKeyDelegate(IntPtr surface);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate void RenderSurfaceDestroyDelegate(IntPtr surface);

    // VTable structure (must match tc_render_surface_vtable in C)
    [StructLayout(LayoutKind.Sequential)]
    public struct RenderSurfaceVTable
    {
        public IntPtr get_size;
        public IntPtr resize;
        public IntPtr get_color_texture_id;
        public IntPtr get_graphics_domain_key;
        public IntPtr destroy;
    }

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_render_surface_new_external")]
    public static extern IntPtr RenderSurfaceNewExternal(
        IntPtr body,
        ref RenderSurfaceVTable vtable,
        nuint vtableSize,
        uint abiVersion);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_render_surface_delete_unowned")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool RenderSurfaceDeleteUnowned(IntPtr surface);

    // ========================================================================
    // Display (tc_display)
    // ========================================================================

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_pool_init")]
    public static extern void DisplayPoolInit();

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_pool_shutdown")]
    public static extern void DisplayPoolShutdown();

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_new", CharSet = CharSet.Ansi)]
    public static extern TcDisplayHandle DisplayNew(string name, IntPtr surface);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_new_offscreen_current", CallingConvention = CallingConvention.Cdecl)]
    public static extern TcDisplayHandle DisplayNewOffscreenCurrent(
        int width,
        int height,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? name);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_new_d3d11_offscreen_current", CharSet = CharSet.Ansi)]
    public static extern TcDisplayHandle DisplayNewD3D11OffscreenCurrent(
        int width,
        int height,
        string name);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_read_offscreen_bgra_current", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayReadOffscreenBgraCurrent(
        TcDisplayHandle display,
        int width,
        int height,
        IntPtr destination,
        nuint rowStride,
        nuint destinationSize);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_free")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayFree(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_alive")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayAlive(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_set_name", CharSet = CharSet.Ansi)]
    public static extern void DisplaySetName(TcDisplayHandle display, string name);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_name")]
    public static extern IntPtr DisplayGetName(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_size")]
    public static extern void DisplayGetSize(TcDisplayHandle display, out int width, out int height);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_resize")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayResize(TcDisplayHandle display, int width, int height);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_color_texture_id")]
    public static extern uint DisplayGetColorTextureId(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_graphics_domain_key")]
    public static extern nuint DisplayGetGraphicsDomainKey(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_validate_output")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayValidateOutput(
        TcDisplayHandle display,
        nuint expectedGraphicsDomainKey,
        out uint colorTextureId);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_add_viewport")]
    public static extern void DisplayAddViewport(TcDisplayHandle display, TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_remove_viewport")]
    public static extern void DisplayRemoveViewport(TcDisplayHandle display, TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_viewport_count")]
    public static extern nuint DisplayGetViewportCount(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_get_first_viewport")]
    public static extern TcViewportHandle DisplayGetFirstViewport(TcDisplayHandle display);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_viewport_at_screen")]
    public static extern TcViewportHandle DisplayViewportAtScreen(TcDisplayHandle display, float px, float py);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_dispatch_pointer_move")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayDispatchPointerMove(
        TcDisplayHandle display, double x, double y);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_dispatch_pointer_button")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayDispatchPointerButton(
        TcDisplayHandle display,
        double x,
        double y,
        int button,
        int action,
        int mods,
        uint clickCount);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_dispatch_wheel")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayDispatchWheel(
        TcDisplayHandle display,
        double x,
        double y,
        double wheelX,
        double wheelY,
        int mods);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_dispatch_key")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayDispatchKey(
        TcDisplayHandle display, int key, int scancode, int action, int mods);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_display_dispatch_text")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool DisplayDispatchText(TcDisplayHandle display, uint codepoint);

    // ========================================================================
    // Viewport Input Manager (tc_viewport_input_manager)
    // ========================================================================

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_input_manager_new")]
    public static extern IntPtr ViewportInputManagerNew(uint vpIndex, uint vpGeneration);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_input_manager_free")]
    public static extern void ViewportInputManagerFree(IntPtr manager);

    // ========================================================================
    // Viewport (tc_viewport) - handle-based API
    // ========================================================================

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_new", CharSet = CharSet.Ansi)]
    public static extern TcViewportHandle ViewportNew(string? name, TcSceneHandle scene);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_free")]
    public static extern void ViewportFree(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_alive")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ViewportAlive(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_scene")]
    public static extern void ViewportSetScene(TcViewportHandle viewport, TcSceneHandle scene);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_scene")]
    public static extern TcSceneHandle ViewportGetScene(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_render_target")]
    public static extern void ViewportSetRenderTarget(TcViewportHandle viewport, TcRenderTargetHandle renderTarget);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_render_target")]
    public static extern TcRenderTargetHandle ViewportGetRenderTarget(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_rect")]
    public static extern void ViewportSetRect(TcViewportHandle viewport, float x, float y, float w, float h);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_enabled")]
    public static extern void ViewportSetEnabled(TcViewportHandle viewport, [MarshalAs(UnmanagedType.U1)] bool enabled);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_enabled")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ViewportGetEnabled(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_depth")]
    public static extern void ViewportSetDepth(TcViewportHandle viewport, int depth);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_depth")]
    public static extern int ViewportGetDepth(TcViewportHandle viewport);

    // Internal entities (for viewport-specific components like camera controllers)
    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_set_internal_entities")]
    public static extern void ViewportSetInternalEntities(TcViewportHandle viewport, TcEntityHandle entityHandle);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_has_internal_entities")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ViewportHasInternalEntities(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_internal_entities_pool")]
    public static extern IntPtr ViewportGetInternalEntitiesPool(TcViewportHandle viewport);

    [DllImport(DISPLAY_DLL, EntryPoint = "tc_viewport_get_internal_entities_id")]
    public static extern TcEntityId ViewportGetInternalEntitiesId(TcViewportHandle viewport);

    // ========================================================================
    // Primitive Mesh Generation (tc_primitive_mesh)
    // ========================================================================

    /// <summary>Creates a box. Release the returned strong reference once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_create_cube")]
    public static extern TcMeshHandle PrimitiveCube(float sizeX, float sizeY, float sizeZ);

    /// <summary>Creates a sphere. Release the returned strong reference once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_create_sphere")]
    public static extern TcMeshHandle PrimitiveSphere(float radius, int meridians, int parallels);

    /// <summary>Creates a cylinder. Release the returned strong reference once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_create_cylinder")]
    public static extern TcMeshHandle PrimitiveCylinder(float radius, float height, int segments);

    /// <summary>Creates a cone. Release the returned strong reference once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_create_cone")]
    public static extern TcMeshHandle PrimitiveCone(float radius, float height, int segments);

    /// <summary>Creates a plane. Release the returned strong reference once with MeshRelease.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_create_plane")]
    public static extern TcMeshHandle PrimitivePlane(float width, float height, int segmentsW, int segmentsH);

    /// <summary>Borrows the shared unit cube. Use MeshAcquire for independent ownership.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_unit_cube")]
    public static extern TcMeshHandle PrimitiveUnitCube();

    /// <summary>Borrows the shared unit sphere. Use MeshAcquire for independent ownership.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_unit_sphere")]
    public static extern TcMeshHandle PrimitiveUnitSphere();

    /// <summary>Borrows the shared unit cylinder. Use MeshAcquire for independent ownership.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_unit_cylinder")]
    public static extern TcMeshHandle PrimitiveUnitCylinder();

    /// <summary>Borrows the shared unit cone. Use MeshAcquire for independent ownership.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_unit_cone")]
    public static extern TcMeshHandle PrimitiveUnitCone();

    /// <summary>Borrows the shared unit plane. Use MeshAcquire for independent ownership.</summary>
    [DllImport(MESH_DLL, EntryPoint = "tc_primitive_unit_plane")]
    public static extern TcMeshHandle PrimitiveUnitPlane();

    // ========================================================================
    // Collision Detection (tc_collision)
    // ========================================================================

    /// <summary>
    /// Update all collider positions in the collision world.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_scene_collision_update")]
    public static extern void SceneCollisionUpdate(TcSceneHandle scene);

    /// <summary>
    /// Check if there are any collisions in the scene.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_scene_has_collisions")]
    public static extern int SceneHasCollisions(TcSceneHandle scene);

    /// <summary>
    /// Get the number of collision pairs detected.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_scene_collision_count")]
    public static extern nuint SceneCollisionCount(TcSceneHandle scene);

    /// <summary>
    /// Contact point data.
    /// </summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TcContactPoint
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 3)]
        public double[] Position;
        public double Penetration;
    }

    /// <summary>
    /// Contact manifold data - information about a collision pair.
    /// </summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TcContactManifold
    {
        public TcEntityId EntityA;
        public TcEntityId EntityB;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 3)]
        public double[] Normal;
        public int PointCount;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 4)]
        public TcContactPoint[] Points;
    }

    /// <summary>
    /// Detect all collisions and get manifolds.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_scene_detect_collisions")]
    public static extern IntPtr SceneDetectCollisions(TcSceneHandle scene, out nuint outCount);

    /// <summary>
    /// Get collision manifold at index.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_scene_get_collision")]
    public static extern IntPtr SceneGetCollision(TcSceneHandle scene, nuint index);

    // ========================================================================
    // Collision World Management
    // ========================================================================

    /// <summary>
    /// Create a new CollisionWorld.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_create")]
    public static extern IntPtr CollisionWorldCreate();

    /// <summary>
    /// Destroy a CollisionWorld.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_destroy")]
    public static extern void CollisionWorldDestroy(IntPtr cw);

    /// <summary>
    /// Get number of colliders in the world.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_size")]
    public static extern int CollisionWorldSize(IntPtr cw);

    /// <summary>
    /// Set the collision world for a scene.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_set_scene")]
    public static extern bool CollisionWorldSetScene(TcSceneHandle scene, IntPtr cw);

    /// <summary>
    /// Get the collision world for a scene.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_get_scene")]
    public static extern IntPtr CollisionWorldGetScene(TcSceneHandle scene);

    /// <summary>
    /// Obtain the scene-owned collision world, creating it on first use.
    /// </summary>
    [DllImport(COLLISION_DLL, EntryPoint = "tc_collision_world_ensure_scene")]
    public static extern IntPtr CollisionWorldEnsureScene(TcSceneHandle scene);

    // ========================================================================
    // C# Component Lifecycle (in termin.dll)
    // ========================================================================

    private const string TERMIN_DLL = "termin";

    /// <summary>
    /// Callback table for C# component lifecycle dispatch.
    /// Must match tc_csharp_callbacks in tc_component_csharp.h.
    /// </summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct CSharpCallbacks
    {
        public IntPtr Start;
        public IntPtr Update;
        public IntPtr FixedUpdate;
        public IntPtr LateUpdate;
        public IntPtr OnDestroy;
        public IntPtr OnAddedToEntity;
        public IntPtr OnRemovedFromEntity;
        public IntPtr OnAdded;
        public IntPtr OnRemoved;
        public IntPtr OnSceneInactive;
        public IntPtr OnSceneActive;
        public IntPtr RefAdd;
        public IntPtr RefRelease;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct CSharpRenderLifecycleCallbacks
    {
        public IntPtr OnRenderAttach;
        public IntPtr PrepareRender;
        public IntPtr OnRenderDetach;
    }

    [DllImport(TERMIN_DLL, EntryPoint = "tc_component_set_csharp_callbacks")]
    public static extern void ComponentSetCSharpCallbacks(ref CSharpCallbacks callbacks);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_component_set_csharp_render_lifecycle_callbacks")]
    public static extern void ComponentSetCSharpRenderLifecycleCallbacks(
        ref CSharpRenderLifecycleCallbacks callbacks);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_component_install_csharp_render_lifecycle")]
    [return: MarshalAs(UnmanagedType.U1)]
    public static extern bool ComponentInstallCSharpRenderLifecycle(IntPtr component);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_component_new_csharp", CharSet = CharSet.Ansi)]
    public static extern IntPtr ComponentNewCSharp(IntPtr csSelf, string typeName);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_component_free_csharp")]
    public static extern void ComponentFreeCSharp(IntPtr component);

    // Runtime type descriptors are the only component publication path.
    [DllImport(INSPECT_DLL, EntryPoint = "tc_runtime_type_descriptor_create", CharSet = CharSet.Ansi)]
    public static extern IntPtr RuntimeTypeDescriptorCreate(
        string typeName, string owner, string? parentName);

    [DllImport(INSPECT_DLL, EntryPoint = "tc_runtime_type_descriptor_destroy")]
    public static extern void RuntimeTypeDescriptorDestroy(IntPtr descriptor);

    [DllImport(INSPECT_DLL, EntryPoint = "tc_runtime_type_registry_commit_descriptor")]
    [return: MarshalAs(UnmanagedType.I1)]
    public static extern bool RuntimeTypeRegistryCommitDescriptor(IntPtr descriptor);

    /// <summary>
    /// tc_runtime_owned_factory. The native descriptor consumes and zeroes
    /// this structure on success and failure alike.
    /// </summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct RuntimeOwnedFactory
    {
        public IntPtr Create;
        public IntPtr Context;
        public IntPtr DestroyContext;
    }

    [DllImport(SCENE_DLL, EntryPoint = "tc_component_type_descriptor_add_facet")]
    [return: MarshalAs(UnmanagedType.I1)]
    public static extern bool ComponentTypeDescriptorAddFacet(
        IntPtr descriptor,
        ref RuntimeOwnedFactory factory,
        int kind,
        [MarshalAs(UnmanagedType.I1)] bool isAbstract,
        string? displayName,
        string? category,
        IntPtr requirements,
        nuint requirementCount,
        IntPtr capabilities,
        nuint capabilityCount);

    // ========================================================================
    // C# Inspect Registration (in termin.dll)
    // ========================================================================

    [DllImport(TERMIN_DLL, EntryPoint = "tc_csharp_inspect_descriptor_create", CharSet = CharSet.Ansi)]
    public static extern IntPtr CSharpInspectDescriptorCreate(string typeName);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_csharp_inspect_descriptor_add_field", CharSet = CharSet.Ansi)]
    [return: MarshalAs(UnmanagedType.I1)]
    public static extern bool CSharpInspectDescriptorAddField(
        IntPtr descriptor, string path, string label, string kind,
        double min, double max, double step);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_csharp_inspect_descriptor_attach")]
    [return: MarshalAs(UnmanagedType.I1)]
    public static extern bool CSharpInspectDescriptorAttach(
        IntPtr inspectDescriptor, IntPtr runtimeDescriptor);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_csharp_inspect_descriptor_destroy")]
    public static extern void CSharpInspectDescriptorDestroy(IntPtr descriptor);

    [DllImport(TERMIN_DLL, EntryPoint = "tc_inspect_set_csharp_callbacks")]
    public static extern void InspectSetCSharpCallbacks(IntPtr getter, IntPtr setter);

    // ========================================================================
    // Logging
    // ========================================================================

    public enum TcLogLevel
    {
        Debug = 0,
        Info = 1,
        Warn = 2,
        Error = 3
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate void TcLogCallback(TcLogLevel level, [MarshalAs(UnmanagedType.LPUTF8Str)] string message);

    [DllImport(BASE_DLL, EntryPoint = "tc_log_set_callback")]
    public static extern void LogSetCallback(TcLogCallback? callback);

    [DllImport(BASE_DLL, EntryPoint = "tc_log_set_level")]
    public static extern void LogSetLevel(TcLogLevel level);
}

/// <summary>
/// A SWIG wrapper owns one native deletion. Its native owner can postpone that
/// deletion while attached or within a temporary lifecycle retain.
/// </summary>
internal sealed class CSharpOwnerRef
{
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate void RefCallback(IntPtr body);

    private static readonly RefCallback RetainCallback = body => FromHandle(body).Retain();
    private static readonly RefCallback ReleaseCallback = body => FromHandle(body).Release();

    static CSharpOwnerRef()
    {
        TerminCore.OwnerRefInit(Marshal.GetFunctionPointerForDelegate(RetainCallback),
                                Marshal.GetFunctionPointerForDelegate(ReleaseCallback));
    }

    // Only the lease is permanently rooted. In the detached state the proxy
    // and its finalizer must remain reachable solely through managed callers.
    private GCHandle _handle;
    private readonly WeakReference<object> _proxy;
    private object? _retained;
    private int _references;
    private HandleRef _pendingPtr;
    private Action<HandleRef>? _pendingDelete;

    internal CSharpOwnerRef(object proxy, IntPtr native, Action<IntPtr, IntPtr> setup)
    {
        if (native == IntPtr.Zero)
            throw new InvalidOperationException("Failed to create a native SWIG object.");
        _proxy = new WeakReference<object>(proxy);
        _handle = GCHandle.Alloc(this);
        try
        {
            setup(native, GCHandle.ToIntPtr(_handle));
        }
        catch
        {
            _handle.Free();
            throw;
        }
    }

    private static CSharpOwnerRef FromHandle(IntPtr ptr) => (CSharpOwnerRef)GCHandle.FromIntPtr(ptr).Target!;

    private void Retain()
    {
        lock (this)
        {
            if (_references++ == 0 && !_proxy.TryGetTarget(out _retained))
                Environment.FailFast("SWIG owner retained after its managed proxy expired.");
        }
    }

    private void Release()
    {
        lock (this)
        {
            if (_references == 0)
                Environment.FailFast("Unbalanced SWIG owner release.");
            if (--_references != 0)
                return;
            _retained = null;
            if (_pendingDelete != null)
                Delete();
        }
    }

    internal void Dispose(HandleRef ptr, Action<HandleRef> delete)
    {
        lock (this)
        {
            _pendingPtr = ptr;
            _pendingDelete = delete;
            if (_references == 0)
                Delete();
        }
    }

    private void Delete()
    {
        _handle.Free();
        _pendingDelete!(_pendingPtr);
        _pendingPtr = default;
        _pendingDelete = null;
    }

    internal sealed class PassPointer : SWIGTYPE_p_tc_pass
    {
        private readonly object _proxy;
        internal PassPointer(IntPtr ptr, object proxy) : base(ptr, false) => _proxy = proxy;
    }
}
