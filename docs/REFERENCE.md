# Tomos Engine Reference

A reference for the engine as it is in the source tree: what each part does, the order things run in, and the public API you use from a game. Paths are relative to `src/Tomos/`. For walkthroughs and recipes see [`DEVELOPING.md`](DEVELOPING.md).

Contents:

1. [Building and integrating](#1-building-and-integrating)
2. [Runtime layout and paths](#2-runtime-layout-and-paths)
3. [Application and the frame](#3-application-and-the-frame)
4. [Layers](#4-layers)
5. [Scenes, nodes and transforms](#5-scenes-nodes-and-transforms)
6. [Systems](#6-systems)
7. [Components](#7-components)
8. [Reflection and serialization](#8-reflection-and-serialization)
9. [Scripts](#9-scripts)
10. [Resources and assets](#10-resources-and-assets)
11. [Rendering](#11-rendering)
12. [UI](#12-ui)
13. [Physics](#13-physics)
14. [Animation](#14-animation)
15. [Audio](#15-audio)
16. [Input](#16-input)
17. [Utilities](#17-utilities)
18. [Limits](#18-limits)

---

## 1. Building and integrating

Requirements:

- CMake 3.28 or newer.
- A C++26 compiler with static reflection: GCC 16+ with `-freflection`.
- Vulkan 1.3 and `glslc` on `PATH`.
- FFmpeg through pkg-config.

Other dependencies are fetched with `FetchContent`; `cmake/TomosDependencies.cmake` has the pinned versions.

A game adds the engine as a subdirectory and links it:

```cmake
add_subdirectory(external/Tomos ${CMAKE_BINARY_DIR}/_tomos)

add_executable(MyGame src/main.cc)
target_link_libraries(MyGame PRIVATE Tomos)
if(TARGET TomosEditor)
	target_link_libraries(MyGame PRIVATE TomosEditor)
endif()
target_link_libraries(MyGame PRIVATE tomos_build_flags)
tomos_enable_ipo(MyGame)

tomos_deploy_runtime(MyGame ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
```

CMake helpers (`cmake/TomosDeploy.cmake`):

| Helper | What it does |
|---|---|
| `tomos_compile_shaders(<name> SOURCES ... [INCLUDE_DIRS ...] [OUTPUT_DIR ...])` | Compiles GLSL to SPIR-V into a custom target. Configure fails on duplicate basenames, or on a basename that an engine shader already uses (SPIR-V is deployed flat). |
| `tomos_deploy_runtime(<app> [ASSETS ...] [RESOURCES ...] [SHADERS ...])` | Post-build: copies engine SPIR-V and any `SHADERS` targets to `<bin>/shaders`, engine and extra resources to `<bin>/resources`, and each `ASSETS` dir to `<bin>/assets`. |
| `tomos_enable_ipo(<target>)` | Enables link-time optimization where supported. |

Options and macros:

| Name | Meaning |
|---|---|
| `TOMOS_BUILD_EDITOR` (option, default `ON`) | Builds the `TomosEditor` library (docked scene editor). |
| `TOMOS_DEBUG` (compile definition) | `1` in Debug, `0` otherwise. Gates the profiler, frame analytics, GPU timestamps, `TLOG_DEBUG` and heap probes. |
| `TOMOS_EDITOR` (compile definition) | `1` for targets that link `TomosEditor`. |

## 2. Runtime layout and paths

`TPath` (`util/path/TPath.hh`) resolves every relative path against the **asset root**, which `TPath::init` discovers once at startup.

Candidates are tried in this order:

1. The config file's directory, if it was given as an absolute path, or the current directory if a relative config path exists.
2. The executable's directory.
3. The current directory.

The first candidate that has an `assets/` subdirectory, or that contains the config file, wins. If none matches, the current directory is used.

- **Config file:** default `tomos.json`. Override it with `TPath::setConfigPath()` before the application is constructed, or pass it to the `TApplication` constructor.
- **Shader lookup:** `VkUtil::resolveShaderPath` looks for `<assetRoot>/shaders/<file>` first, then `<executableDir>/shaders/<file>`.

`TEngineConfig` (`util/config/TConfig.hh`) is loaded from the config file:

| Key | Default | Notes |
|---|---|---|
| `windowWidth`, `windowHeight`, `windowTitle` | 1280, 720, "Tomos Engine" | Only seeded from the constructor's `TWindowProps` when no config file exists yet. |
| `windowMode` | `windowed` | `windowed` / `borderless` / `exclusive`. |
| `presentMode` | `mailbox` | `fifo` / `mailbox` / `immediate`, with fallbacks. |
| `msaa` | 4 | Scene MSAA sample count. The renderer uses the highest count the device supports at or below it (8, 4, 2, else 1). |

## 3. Application and the frame

`TApplication` (`core/app/TApplication.hh`) is a singleton (`TApplication::get()`). The game derives from it, calls `initGpu()` once the window exists, then pushes layers. Passing `TOMOS_DEBUG != 0` to `initGpu` turns validation layers on in Debug builds.

It owns:

| Member | Accessor | Purpose |
|---|---|---|
| `TConfigManager` | `configManager()`, `config()` | Loaded config. |
| `TSceneManager` | `sceneManager()` | Current scene, queued switches, play/pause. |
| `TWindow` | `window()` | GLFW window. |
| `TVkGpu` | `gpu()` | Vulkan device, swapchain, renderer. |
| `TAssetSystem` | `assetSystem()` | Global glTF package registry. |
| `TAssetLoadQueue` | `assetLoadQueue()` | Background glTF decoding. |
| `TLayerStack` | `layerStack()` | Layers and overlays. |
| `TTime` | `time()` | Frame and fixed time. |
| `TFrameAllocator` | `frameAllocator()` | Per-frame bump allocator. |

`run()` executes this per frame:

```
frameAllocator.beginFrame
time.tick                                  dt = time.dt() (0 while paused)
apply pending window mode
sceneManager.switchPoint                   queued scene switch happens here
assetLoadQueue.tick(scene)                 GPU upload + register finished decodes
TInput::beginFrame
  ↓
base layers onUpdate (bottom → top)        TSceneLayer ticks the ECS here
  ↓
gpu.startFrame                             wait fence, drain retire slot, apply resizes, acquire, begin cmd
  ↓
overlays onUpdate                          UI layers build their frame
  ↓
all layers onRender (bottom → top)         TSceneLayer populates TFrameState, then gpu.render()
  ↓
gpu.endFrame                               submit + present
window.onUpdate                            poll events
frameAllocator.endFrame                    arena rewinds; frame pointers become invalid
```

`TVkGpu::render()` uploads `TFrameState` into the current frame's buffers, then has the renderer record all passes (see [Rendering](#11-rendering)).

## 4. Layers

`TLayer` (`core/layers/TLayer.hh`) has `onAttach`, `onDetach`, `onUpdate(dt)`, `onRender` and `onEvent`.

`TLayerStack` keeps layers below overlays:

- Updates and renders run bottom to top.
- Events are dispatched top to bottom; a layer marks an event handled with `setHandled()`.

`TSceneLayer` (`core/layers/TSceneLayer.hh`) runs the current scene:

- **`onAttach`:** calls `startScene(scene())`, which registers the default systems, activates the scene, then calls `onSystemsReady()` once.
- **`onUpdate`:** when the simulation is playing, runs `earlyUpdate` → `update` → `computeTransforms` → `lateUpdate` over all systems. When paused (`TSceneManager::setSimulationPlaying(false)`), only animation, animated textures, the camera, mesh bones and the static sprite grid tick, so the editor viewport stays live. Scripts, physics and audio stop.
- **`onRender`:** runs `computeTransforms` again (overlays may have moved nodes), fills `TFrameState` (camera, meshes, lights, color grade, sprites, sprite rigs, particles, in that order), then calls `gpu->render()`.

`TSceneLayer::scene()` and `TSceneLayer::system<T>()` are static shortcuts to the current scene and its systems.

## 5. Scenes, nodes and transforms

### TScene

`TScene` (`core/scene/TScene.hh`) is the unpooled root node of a level. It owns:

- `ecs()`: the systems.
- `store()`: a `TLevelStore` that pools every other node and component.
- `resources()`: the scene's `TSceneResourceBag` of textures and audio.

Lifecycle:

- `createNode(name)` makes a pooled node; attach it with `addChild`.
- Override `onSystemsReady()` to spawn content. It runs once per scene instance, after systems are registered and the scene is active.
- `clearLevel()` destroys every pooled node and component; the root survives.

### TSceneManager

`TSceneManager` (`core/scene/TSceneManager.hh`):

- **`queueScene(factory)`** schedules a switch, which happens at the next `switchPoint()` (start of frame). The switch:
  1. waits for the GPU to go idle,
  2. clears the old level and its resource bag,
  3. builds the new scene,
  4. calls `TSceneLayer::startScene` on it.
- **`isSimulationPlaying()` / `setSimulationPlaying()`** control the paused mode described above.

### TSceneNode

`TSceneNode` (`core/scene/TSceneNode.hh`) public fields:

| Field | Meaning |
|---|---|
| `m_id` | Stable id, used by save/load and `findById`. |
| `m_name` | Name, used by `findByName`. |
| `m_transform` | Local TRS. |
| `m_dynamic` | Movable flag. |
| `m_transient` | When set, the node and its subtree are not saved; whoever created it must rebuild it after a load. |

API:

- **Hierarchy:** `addChild`, `removeChild`, `reparent` (no-op for null, self or descendants), `getParent`, `getChildren`, `root()`.
- **Lookup:** `findById`, `findByName` (search the subtree).
- **Components:**
  - `emplaceComponent<T>(args...)` allocates in the level store.
  - `addComponent(std::unique_ptr<T>)` adopts an existing component.
  - `removeComponent(T*)`.
  - `getComponent<T>()` throws if missing; `findComponent<T>()` returns null. Both match with `dynamic_cast`, so a derived component also matches its base type.
- **Handles:** `handle()` returns a `TNodeHandle`; `store()->getNode(handle)` turns it back into a node, and returns null after the node is destroyed. Keep handles, not raw pointers, across frames.
- **Destroy:** `store()->destroyNode(handle)`. `removeChild` only detaches.

### Transforms

`TTransform` (`util/transform/TTransform.hh`) stores local translation, rotation and scale. Its setters (`setTranslation`, `setRotation`, `setScale`, `setLocalTRS`, `translate`) mark it dirty.

- **Cached globals:** `getGlobalMatrix()` / `getGlobalInvMatrix()` hold the values from the last `TScene::computeTransforms()`, which only recomputes dirty subtrees.
- **Live value:** `TSceneNode::worldMatrix()` multiplies local matrices up the parent chain and is always current. Use it for anything that runs before `computeTransforms` in a frame (physics, scripts in `update`) or after a late edit.
- **Change detection:** `globalVersion()` increments whenever the global matrix is recomputed, parent changes included. Caches use it to detect moves; physics statics and the sprite grid do. `addChild` marks the child dirty, so reparenting bumps it too.
- **Decomposition:** `decomposeTRS(mat4)` (`util/math/TDecompose.hh`) returns translation, scale-free rotation and per-axis scale.

### Saving and loading

`TSceneSerializer` (`core/scene/TSceneSerializer.hh`):

- **`saveToFile(scene, assets, path)`** writes JSON: the glTF assets in use, plus the node tree with each node's id, name, transform and components. Transient nodes are skipped.
- **`loadFromFile(scene, assets, gpu, loadQueue, path, opts)`** does the following:
  1. With `m_replaceChildren` (the default), clears the children and the resource bag.
  2. Queues loads for missing glTF assets; this is non-blocking, and mesh/clip refs rebind when the assets arrive.
  3. Rebuilds nodes and components.
  4. Wires `TNodeHandle` fields by node id.

## 6. Systems

`TSystem` (`systems/TSystem.hh`) interface:

| Method | When it runs |
|---|---|
| `matches(component)` | Decides which components the system receives. `TTypedSystem<T>` matches by `dynamic_cast`, so derived components reach their base system. |
| `bind(const TSystemContext&)` | Once at scene start, before components attach. The context carries `m_scene`, `m_gpu`, `m_assets`, `m_time` and `m_ecs`. |
| `componentCreated` / `componentDestroyed` | When a matching component is added to or removed from a live scene. |
| `earlyUpdate` / `update` / `lateUpdate` | Per frame, in registration order. |

`TECS` (`core/ecs/TECS.hh`) holds the systems:

- `addSystem(unique_ptr)` adds one.
- `getSystem<T>()` throws if the system is missing; `maybeGetSystem<T>()` returns null.
- `systems()` lists them all.

`TSceneLayer::registerDefaultSystems` adds these if they are not already present, in this order:

| # | System | Handles |
|---|---|---|
| 1 | `TScriptSystem` | `TScriptComponent` |
| 2 | `TPhysicsSystem` | rigid bodies, colliders, springs |
| 3 | `TAnimationSystem` | `TAnimatorComponent` |
| 4 | `TAnimatedTextureSystem` | (no components) advances animated textures in use |
| 5 | `TCameraSystem` | cameras |
| 6 | `TMeshSystem` | meshes and skinned meshes |
| 7 | `TLightSystem` | lights |
| 8 | `TColorGradeSystem` | `TColorGradeComponent` |
| 9 | `TSpriteSystem` | sprites |
| 10 | `TSpriteRigSystem` | sprite rigs |
| 11 | `TParticleSystem` | particle emitters |
| 12 | `TAudioSystem` | audio |

Each phase iterates the systems in this order, so scripts run before physics in `update`, and physics writes interpolated poses at the end of its own `update`. A script that needs this frame's physics result (for example a follow camera) should read it in `lateUpdate`.

A game adds its own systems with `ecs().addSystem(...)` before the scene starts. Systems added later are not bound.

## 7. Components

Engine components and their serialized type keys:

| Component | Type key | System | Notes |
|---|---|---|---|
| `TCameraComponent` | `camera` | Camera | Perspective (`m_fov`, vertical radians) or orthographic (`m_orthoHalfHeight`). The lowest active node id is the active camera. |
| `TLightComponent` | `light` | Light | `Point`, `Directional`, `Spot`, `Ambient`. Ambient lights only add `color × intensity` to the ambient term. |
| `TMeshComponent` | `mesh` | Mesh | Borrows a mesh and material from a `TGpuAsset`; optional bag texture overrides. |
| `TSkinnedMeshComponent` | `skinnedMesh` | Mesh | Adds `m_joints`; bone matrices are computed in `TMeshSystem::lateUpdate`. |
| `TAnimatorComponent` | `animator` | Animation | Clip playback, crossfades, optional state machine. |
| `TSpriteComponent` | `sprite` | Sprite | World-space billboard sprite. |
| `TSpriteRigComponent` | `spriteRig` | Sprite rig | Cut-out sprite animation from a JSON rig. |
| `TParticleEmitterComponent` | `particleEmitter` | Particle | GPU particles. |
| `TAudioComponent` | `audio` | Audio | Clip from the scene bag; spatial or 2D. |
| `TRigidBodyComponent` | `rigidBody` | Physics | Dynamic or kinematic body. |
| `TColliderComponent` | `collider` | Physics | Sphere, box (OBB), capsule, cylinder; trigger option. |
| `TSpringComponent` | `spring` | Physics | Spring-damper between this node and another node or a world anchor. |
| `TColorGradeComponent` | `colorGrade` | Color grade | Scene color grade (see [Post processing](#post-processing)). |
| `TScriptComponent` | `script` | Script | Wraps a `TScript`; saved as `{ "type": "script", "script": "<name>", ...fields }`. |

## 8. Reflection and serialization

Component and script fields are serialized and edited through C++26 static reflection (`util/reflect/`). Only **public non-static data members** take part. Public base classes come first, so a derived type inherits its base's fields.

Annotations (`TOMOS_ANN( Reflect::X{...} )`, defined in `util/reflect/TReflectAttr.hh`):

| Annotation | Effect |
|---|---|
| `Skip` | Not saved, not shown in editors. |
| `UiSkip` | Saved, but hidden from the default editor. |
| `Flatten` | Merge a nested aggregate's fields into the parent JSON object. |
| `JsonKey{"name"}` | JSON key override (default is the member name without `m_`). |
| `UiLabel{"text"}` | Editor label. |
| `UiRange{min, max}` | Slider range for float/int fields. |
| `Degrees` | Stored in radians, edited in degrees. |
| `UiColor` | Color picker for `vec3`/`vec4`. |
| `ComponentMeta{"key", "Label"}` | Registry type key and label for a component class. |
| `DataMeta{"key", "Label"}` | Plain data aggregate nested in scripts/components (not a component). |

Supported field types:

- scalars, enums (saved as lowercase names) and `std::string`
- `glm::vec2/3/4`, `glm::quat` and `glm::mat4`
- `TNodeHandle`, saved as the node id and re-wired on load
- reflected aggregates
- `std::vector<T>` and `std::unordered_map<std::string, T>`

Entry points:

- **`Reflect::saveFields(obj)` / `loadFields(obj, json)`:** JSON. Missing keys keep their defaults, and an unknown enum value logs a warning and keeps the default.
- **`Reflect::editFields(obj)`:** ImGui widgets for scalar, enum, vector, color and node-handle fields. Nested aggregates are not drawn.

### Registering a component

```cpp
class TOMOS_ANN( Tomos::Reflect::ComponentMeta{ "health", "Health" } ) HealthComponent : public Tomos::TComponent
{
public:
    float m_max     = 100.0f;
    float m_current = 100.0f;
    void  onLoaded() { m_current = std::min( m_current, m_max ); }  // optional
};

Tomos::TComponentRegistry::get().registerType( Tomos::Reflect::makePodComponent<HealthComponent>() );
```

`makePodComponent<T>( postLoad = nullptr )` builds save and load for `T`:

- **On save:** if `T` has `syncSaveRefs(const TAssetSystem&)` or `syncSaveRefs(const TSceneResourceBag&)`, it is called first, to fill refs from live pointers.
- **On load:**
  1. Fields are loaded.
  2. `T::onLoaded()` runs if present; it is inherited, so a component derived from `TCameraComponent` gets the camera's hook.
  3. The optional `postLoad(obj, ctx, json)` runs; it receives the resolve context (asset system, resource bag, GPU).

Type matching is exact (`typeid`), so a derived component saves under its own key, not its base's.

## 9. Scripts

`TScript` (`systems/script/TScript.hh`) is gameplay code attached through a `TScriptComponent`.

- **Hooks:** `onAttach`, `onDetach`, `earlyUpdate`, `update`, `lateUpdate`.
- **`node()`** returns the owning node; it throws if called before `onAttach`.

```cpp
class Spinner : public Tomos::TScript
{
public:
    float m_speed = 1.0f;  // public fields are saved
    void  update( float p_dt ) override { node().m_transform.setRotation( /* ... */ ); }
};

Tomos::TScriptRegistry::get().registerType<Spinner>( "Spinner" );
node.addComponent( Tomos::TScriptComponent::make<Spinner>() );
```

- `registerType<T>(name)` registers the factory and field save/load, and records `T`'s name, so `TScript::typeName()` returns it without an override.
- A script whose type was not registered has an empty name and is skipped on save.
- `TScriptUtils::findScript<T>(node)` and `requireScript<T>(node)` find a script instance on a node.

`onAttach` runs as soon as the component is added to a live scene, including during a scene load.

## 10. Resources and assets

Ownership is split between two holders. Components only borrow pointers from them.

| Holder | Owns | Lifetime |
|---|---|---|
| `TAssetSystem` (`systems/asset/TAssetSystem.hh`), global | `TGpuAsset` packages: meshes, materials, textures, animation clips and a node template. | Until replaced or cleared. |
| `TSceneResourceBag` (`core/scene/TSceneResourceBag.hh`), per scene | Images (static and animated) and audio clips, deduped by path. | Cleared on scene switch and scene load. |

Both expose `generation()`, which bumps when contents are cleared or replaced. Components store the generation they bound against, and rebind or drop their borrows when it changes.

### TAssetSystem

- **`registerAsset(unique_ptr&, gpu, replace)`** registers by name. With `p_gpu` set, displaced GPU objects are retired rather than destroyed immediately. It refuses a same-name replace unless `replace` is true.
- **`maybeGetAsset(name)` / `find(nameOrPath)` / `getAsset(name)`** look up an asset; `getAsset` throws if it is missing.
- **`TGpuAsset::instantiate(store, parent)`** spawns the package's node hierarchy, with meshes and skins.

### TAssetLoadQueue

`TAssetLoadQueue` decodes glTF on one worker thread (Assimp + stb). `tick()` uploads finished packages on the main thread and registers them.

- `requestLoad(path)` returns a `TAssetLoadHandle`.
- `status()`, `isReady()`, `onComplete()`, `waitUntilReady()` and `instantiate()` work on that handle.

`TGltfLoader::uploadMesh(cpuMesh, gpu)` uploads a procedural mesh. Wrap several uploads in `gpu.beginUploadBatch()` / `endUploadBatch()`.

### TSceneResourceBag

- **`loadImage(gpu, path, addr, required, filter)`:** path-deduped. On failure it returns `gpu.missingTexture()` when `required`, else null.
- **`resolveTexture` / `bindTexture` / `releaseTexture`:** static or animated textures (GIF, animated WebP, video through FFmpeg) referenced by a `TBagAnimatedTextureRef` (path, loop, playing, speed). Animated textures advance only while something uses them.
- **`getOrCreateClip(path, name)`:** audio clips.
- **`clear(gpu)`:** retires every GPU image and bumps the generation.

`TMeshPrimitives::makeBox`, `makePlane` and `makeUVSphere` build simple meshes. `boxAsset(gpu, assets, name, materialDesc)` registers a box with one material as a named asset (or returns the existing one), so mesh components using it save and load by name.

## 11. Rendering

### TVkGpu

`TVkGpu` (`gpu/vulkan/TVkGpu.hh`) owns the device, swapchain, frames in flight (`g_kFramesInFlight = 3`), upload batching and the renderer.

| Member | Purpose |
|---|---|
| `retire(buffer / image / descriptor set)` | Destroys the object once no frame in flight can use it. Never destroy GPU objects directly while frames may be using them. Retiring an image also frees its bindless texture slot. |
| `createMaterial(TVkMaterialDesc)` | Creates a material and uploads its optional technique storage data to device memory. |
| `uploadBuffer`, `uploadImage`, `updateImage` | Staged uploads; they batch when called inside `beginUploadBatch` / `endUploadBatch`. |
| `defaultTexture()`, `missingTexture()` | A 1×1 white texture and a missing-texture placeholder. |
| `frameState()` | The `TFrameState` the systems fill each frame. |
| `renderer()` | The `TVkClusteredRenderer`. |
| `setRenderDestination`, `requestRenderExtent` | Render offscreen (the editor uses this to draw the scene into a texture). |

### Frame state

`TFrameState` (`gpu/vulkan/TVkPass.hh`) is rebuilt every frame by `populate()` calls. It holds:

- camera matrices, `m_near` / `m_far`, `m_time` / `m_dt`
- `m_drawCalls`, `m_instances` and `m_bones`
- `m_lights` and `m_ambient`
- `m_sprites`, `m_spriteBatches` and `m_shadowSpriteBatches`
- `m_emitters`
- `m_grade`, the optional scene color grade

Each `TDrawCall` carries its mesh, material, instance range, `m_castShadow`, `m_visible` (camera-culled draws stay in the list for shadows), `m_skinned` and world `m_bounds`.

`TMeshSystem::populate`:

- frustum-culls each mesh;
- keeps off-screen casters whose shadow can still reach the visible range;
- sorts opaque draws by technique, skinning, sidedness, material and mesh;
- merges contiguous instances of the same mesh and material into one draw.

### Passes

`TVkClusteredRenderer::render` records, in order:

1. **Shadows.**
   - Each shadow-casting light renders into a 2D shadow-map array: point lights 6 faces, directional lights 4 cascades, spot lights 1 layer.
   - Mesh casters are culled per layer against that layer's light frustum.
   - Sprite casters use `shadow_sprite.vert`.
2. **Cluster cull.** A compute pass assigns lights to a 16×9×24 view-space grid.
3. **Forward.**
   1. Opaque and alpha-tested meshes, skipping redundant pipeline/material/buffer binds.
   2. Cutout sprites.
   3. Blend meshes, sorted back to front.
   4. Blend sprites.

   Everything renders into HDR (MSAA when enabled).
4. **Particle simulation.** Compute.
5. **Particle draw.** Additive. This pass also resolves MSAA color and depth into the 1x targets, so it always runs.
6. **Post stack.** Then the swapchain or the offscreen destination.

### Materials and techniques

`TVkMaterialDesc`:

- **Factors:** base color, emission, metallic, roughness, normal scale and alpha cutoff.
- **Alpha and sidedness:** `TMatAlpha` (`Opaque`, `Mask`, `Blend`) and `m_doubleSided`.
- **Technique:** `m_technique`.
- **Textures:** up to four borrowed (base, metallic-roughness, emission, normal).
- **Storage data:** optional `m_storageData`, bound read-only at set 1, binding 5.

Factor setters (`setBaseColorFactor`, ...) update the material's uniform buffer.

`TMeshTechniqueId`:

- **`Forward`:** PBR shading (`forward.vert` / `forward.frag`, skinned variants).
- **`Ground`:** a cell-grid terrain shader (`ground.vert` / `ground.frag`). It reads a layer table and per-cell ids from the material's storage buffer and samples textures from the bindless table.

### Bindless texture table

`TVkTextureTable` (`gpu/vulkan/TVkTextureTable.hh`) is one descriptor set with an array of up to 4096 sampled textures.

- `renderer->textureSlot(image)` returns a slot. Slot 0 is the default texture, which is also what you get when the table is full.
- Freed slots are recycled once no frame in flight can read them.
- Sprites, the ground technique and the canvas UI index this table.

### Sprites

`TSpriteComponent` fields:

| Field | Meaning |
|---|---|
| `m_mode` | Billboard mode: `Spherical`, `Cylindrical` (upright) or `Fixed`. |
| `m_size`, `m_color`, `m_uvMin` / `m_uvMax`, `m_rotation` | Quad size, tint, UV range and rotation. |
| `m_pivot` | Point of the quad placed on the node position, in billboard space: `(0.5, 0.5)` centre (default), `(0.5, 0)` bottom centre for things standing on the ground. Rotation turns about it; shadows start at the quad's base. |
| `m_alphaMode` | `Cutout` (depth-written, drawn with opaques, alpha-to-coverage under MSAA) or `Blend` (sorted, no depth write). |
| `m_shadowMode` | `None`, `Upright` (a card turned to the light), `AsRendered` or `Contact` (round shadow at the base). |
| `m_emissive` | 0 = lit by ambient and clustered lights, 1 = fullbright. |
| `m_static` | Puts the sprite in a uniform XZ grid, so only cells near the camera are visited each frame. Leave it false for moving sprites. |

`TSpriteInstancesComponent` is a `TSpriteComponent` drawn at many node-local positions (`setPositions`). The inherited fields are the shared style. The batch is rejected as a whole by its bounds, then each copy is culled like a dynamic sprite. Use it for scattered decoration instead of a node per copy. It is never saved, so keep it on a transient node and rebuild it after a load.

`TSpriteRigComponent` plays a JSON rig (`TSpriteRigAsset`):

- **Parts:** body-part images per facing (`Down`, `Side`, `Up`; `Side` is mirrored for the other direction), animated by clips of per-part keys.
- **Facing:** `m_heading` is the world XZ direction the character faces; each frame the drawn facing is picked from it and the camera, so it stays right while the camera turns. With `m_faceMovement` (default) the system turns `m_heading` toward the node's movement.
- **Shadow:** one body shadow record.
- **Hot reload:** rig files are polled for changes every 0.5 s.
- **API:** `play(clip)` switches clips.

### Lights and shadows

`TLightSystem::populate`:

- writes up to 128 lights;
- assigns shadow-map layers from the 16 available, in node-id order;
- logs once when the light cap or the shadow layers run out.

Directional shadows use 4 cascades covering up to 280 view units (`util/math/TDirShadow.hh`). Spot shadows use a perspective projection built from the outer cone.

### Post processing

The post stack (`renderer->postStack()`) runs `TPostFog` (off by default), `TPostBloom` (dual Kawase), then `TPostTonemap`.

Each effect derives from `TPostEffect` (`onResize`, `record`, `m_enabled`). Effects read `ctx.m_hdr`, write `ctx.m_hdrOther`, then call `swapHdr()`.

`TPostTonemap` applies exposure, an ACES-fitted curve, then lift/gamma/gain, contrast, saturation and tint, then a vignette.

- **Default grade:** its base `TColorGrade` fields.
- **Scene override:** when the scene has an enabled `TColorGradeComponent`, that component's grade is used instead (exposure through vignette strength). The component is saved with the scene; write to it from gameplay code to animate the grade.

## 12. UI

`TUiLayer` (`ui/TUiLayer.hh`) is an overlay that owns a `TUiBackend`:

- `onUpdate` starts the backend frame and calls your `onUi(dt)`.
- `onRender` draws into the swapchain after the scene.

The first UI layer of a frame may clear when the scene renders offscreen; later UI layers load.

Backends:

- **`TImGuiBackend`:** Dear ImGui (docking).
  - `ioBlocksGameInput()` tells game input whether ImGui is consuming the mouse or keyboard; pass it as a `BlockFn`.
  - `registerTexture()` exposes Vulkan images to ImGui.
- **`TCanvasBackend`:** an immediate-mode canvas (`ui/canvas/TCanvas.hh`) in screen pixels with a top-left origin.
  - Drawing calls: `rect`, `image`, `imageRotated`, `nineSlice` and `text`.
  - `TFont::load(gpu, path, pixelHeight)` bakes ASCII 32..127 from a TTF.
  - Textures come from the bindless table, so a frame is a single draw call.
  - Images must be released through `TVkGpu::retire`.

### Scene editor

`TSceneEditorLayer(scene, scenePath)`, from the `TomosEditor` library, is a docked editor overlay. Its panels:

- hierarchy and inspector
- viewport (the scene renders into a texture)
- asset browser and console
- renderer and physics debug
- performance

Shortcuts:

| Key | Action |
|---|---|
| Tab | Toggle cursor capture. |
| Q / W | Translate gizmo. |
| E | Rotate gizmo. |
| R | Scale gizmo. |

Save and load go through `TSceneSerializer`. `context().m_afterLoad` runs after a load, for glue that isn't serialized.

## 13. Physics

`TPhysicsSystem` (`systems/physics/TPhysicsSystem.hh`) runs a fixed-step simulation:

- **Step:** `TTime::fixedDt()` (default 1/60 s). At most 8 steps per frame; frame time is clamped to 0.25 s.
- **Gravity:** (0, −9.81, 0).
- **Rendering:** after stepping, nodes receive an interpolated pose (position mixed, orientation slerped by the leftover fraction).

Each fixed step runs:

1. **Springs.**
2. **Integration:** linear and angular velocity, damping, gravity scale.
3. **Collision:** broadphase, contact, impulse resolve with restitution above 0.5 m/s inbound speed.

Bodies:

- **Dynamic** bodies (`TRigidBodyComponent`, mass > 0, not `m_kinematic`) own their simulated pose.
  - Move them with forces (`addForce`, `addTorque`, `addForceAtPoint`) or with `teleportTo(pos[, rot])`.
  - `stop()` zeros their velocities.
  - Editing the node transform directly is detected and treated as a teleport.
- **Kinematic** bodies follow their node.
- **Colliders with no rigid body** are static.

Colliders (`TColliderComponent`):

- **Shapes:** `Sphere`, `Box` (oriented), `Capsule` and `Cylinder`. Sizes are local and scaled by the node's world scale.
- **Filtering:** `m_layer` / `m_mask` bits (`TPhysicsLayer::g_default`, `g_static`, `g_dynamic`, `g_player`, `g_trigger`, `g_projectile`, `g_all`). Two colliders interact only if each one's layer is in the other's mask.
- **Triggers:** `m_isTrigger` makes the collider report overlaps without a collision response. `m_onOverlap(self, other, phase)` receives `Enter`, `Stay` and `Exit`; `setOverlapListener` gets every pair.

Broadphase:

- **Movers** go into a per-step spatial hash (`m_broadphaseCellSize`, default 2).
- **Statics** sit in a cached 8-unit grid that is rebuilt only when a static collider is added, removed, moved or resized. Static pairs are never tested against each other.
- **Oversized colliders:** any collider spanning more than `m_maxBroadphaseCellRefs` cells is paired with everything.

`TSpringComponent` joins its node (A) to `m_other` or to `m_worldAnchor`, with optional local offsets. A negative rest length means "use the distance at the first step".

## 14. Animation

`TAnimatorComponent` plays a `TAnimationClip` borrowed from a `TGpuAsset`.

- **Playback:** `play(clip)` and `crossfadeTo(clip, duration)`. A negative duration uses `m_defaultFadeDuration`; a zero or negative result hard-cuts.
- **Control:** `stop()` and `seek(t)`.
- **Settings:** `m_speed` and `m_looping`.

The animation system samples translation, rotation and scale channels by joint node name in `update`, before `computeTransforms`.

`TAnimStateMachine` (`m_stateMachine`) is an optional state machine:

- **States** are added with `addState` (a clip, speed and loop flag).
- **Transitions** are added with `addTransition(from, to, boolParam, value, fade)`; an empty `from` means any state.
- **Driving it:** `setBool`, `requestState`, then `start(initial)`.

Skinned meshes compute bone matrices in `TMeshSystem::lateUpdate`, up to 128 bones per skin and 16,384 per frame.

## 15. Audio

`TAudioSystem` uses miniaudio with a single listener. The listener follows the active camera in `lateUpdate`, with Y up.

`TAudioComponent` fields and calls:

| Member | Meaning |
|---|---|
| clip ref | A clip from the scene bag, by path and name. |
| `m_volume`, `m_pitch` | Volume and pitch. |
| `m_minDistance`, `m_maxDistance` | Attenuation range. |
| `m_looping` | Loop playback. |
| `m_spatial` | Positioned at the node, or 2D when false. |
| `m_playOnStart` | Start playing when the component starts. |
| `play(restart)`, `stop()` | Playback control. |

## 16. Input

`TInput` (`core/input/TInput.hh`) polls GLFW directly:

- **Keys and mouse buttons:** `keyDown`, `keyPressed(key, wasDown)` (rising edge; keep `wasDown` per caller), `mouseButtonDown`, `mouseButtonPressed`.
- **Mouse:** `mousePosition`, `mouseDelta` (reset each frame in `beginFrame`), `discardMouseDelta`.
- **Gamepad:** `gamepadPresent`, `gamepadButtonDown/Pressed` and `gamepadAxis` (with a deadzone).

Every query takes an optional `BlockFn`. When it returns true the input reads as released; pass `TImGuiBackend::ioBlocksGameInput` so UI focus blocks gameplay.

`TActionMap` (`core/input/TActionMap.hh`) maps named actions to bindings:

- **Bindings:** keys, mouse buttons, gamepad buttons and axes, and key pairs (`bindKeyAxis`).
- **Contexts:** each binding belongs to a `TInputContext` (`Gameplay`, `UI` or `Any`); only bindings in the active context, plus `Any`, apply.
- **Queries:** `down`, `pressed` and `value`. Digital bindings are OR'd; analog contributions are summed and clamped to [−1, 1].

Window events (`core/events/`) reach layers through `onEvent`. Use `TEventDispatcher::dispatch<T>(fn)` to handle a specific type.

## 17. Utilities

| Area | API |
|---|---|
| Logging (`util/logger/TLogger.hh`) | `TLOG_INFO()`, `TLOG_WARN()`, `TLOG_ERROR()` stream a line; `TLOG_DEBUG()` compiles out when `TOMOS_DEBUG` is 0; `TLOG_WARN_ONCE()` warns once per call site. |
| CLI (`util/cli/TCliArgs.hh`) | `addFlag`, `addOption` (string / int / unsigned), `parse(argc, argv)` (`--opt value`, `--opt=value`, bundled short flags), `helpRequested()`, `helpText()`. |
| Time (`util/time/TTime.hh`) | `dt()` (0 while paused), `realDt()`, `elapsed()`, `fixedDt()` / `setFixedDt()`, `setPaused()`. |
| Random (`util/random/TRandom.hh`) | Seeded value-type RNG: `nextInt`/`nextUInt` (inclusive), `nextFloat` ([min, max)), `nextBool(p)`, `shuffle`. `TRandom::global()` for unseeded use. Not thread-safe. |
| Memory (`util/memory/`) | `TLevelStore` (per-scene node pool and component storage), `THandle` / `TNodeHandle`, `TArena`, and `TFrameAllocator` (`TFrameAllocator::get().arena()` with `TArenaAllocator<T>` for per-frame containers; invalid after the frame). |
| Math (`util/math/`) | `TAABB` (`valid`, `invalid`, `expand`, `transformed`, `corners`), `extractFrustumPlanes`, `aabbIntersectsFrustum`, `sphereIntersectsFrustum`, `perspectiveVk` / `orthoVk` (Vulkan depth 0..1, Y flipped), `decomposeTRS`, CSM and point-shadow helpers. |
| Images (`util/image/TImageLoad.hh`) | `createSampledImageFromFile(gpu, path, filter, addr)`. |
| Profiling (`util/profile/`, Debug only) | `TOMOS_PROFILE_SCOPE(name)`, GPU pass timestamps, frame analytics, and `TOMOS_HEAP_PROBE(label)` for heap growth inside a scope. |

## 18. Limits

From `gpu/TRenderLimits.hh` and related headers:

| Limit | Value |
|---|---|
| Frames in flight | 3 |
| Instances per frame | 10,000 |
| Lights per frame | 128 |
| Lights per cluster | 64 |
| Cluster grid | 16 × 9 × 24 |
| Shadow-map layers | 16 at 2048² |
| Directional cascades | 4 |
| Directional shadow distance | 280 view units |
| Sprites per frame | 32,768 |
| Bindless textures | 4,096 |
| Particles | 65,536 |
| Emitters | 64 |
| Particle textures | 64 |
| Ground layers | 32 |
| Bones per skin / per frame | 128 / 16,384 |
| Physics steps per frame | 8 |
