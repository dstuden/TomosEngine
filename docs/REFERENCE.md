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
| `tomos_deploy_runtime(<app> [ASSETS ...] [RESOURCES ...] [SHADERS ...])` | Copies engine SPIR-V and any `SHADERS` targets to `<bin>/shaders` (an always-run target, so shader-only edits deploy), engine and extra resources to `<bin>/resources`, and each `ASSETS` dir to `<bin>/assets`. |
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
| `windowMode` | `windowed` | `windowed` / `borderless` / `exclusive` (`TWindowMode`). |
| `presentMode` | `mailbox` | `fifo` / `mailbox` / `immediate` (`TPresentPolicy`), with fallbacks. |
| `msaa` | 4 | Scene MSAA sample count. The renderer uses the highest count the device supports at or below it (8, 4, 2, else 1). |
| `masterVolume` | 1 | Master audio bus volume, 0..1. |

`TProperty<T>` fields take scalars, strings and enums (stored as lowercase enumerator names); a property reads as its value and assigns from one. Games keep their own settings in sections: `configManager().section<T>( "key" )` (`T` a default-constructible reflected aggregate) returns the `T` loaded from that key on first use, the same instance afterwards; `save()` writes the engine keys at the root, each section under its key, and keeps keys nothing read.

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
| `TAudioDevice` | `audio()` | Audio engine, clip cache, buses, one-shots and streams; outlives scenes. |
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
audio.tick                                 reclaim finished one-shots and streams
frameAllocator.endFrame                    arena rewinds; frame pointers become invalid
```

`dispatchEvent(event)` is public: window events go through it, and games raise their own events the same way. The application handles close and resize, then layers see the event top to bottom until one marks it handled.

`TVkGpu::render()` uploads `TFrameState` into the current frame's buffers, then has the renderer record all passes (see [Rendering](#11-rendering)).

## 4. Layers

`TLayer` (`core/layers/TLayer.hh`) has `onAttach`, `onDetach`, `onUpdate(dt)`, `onRender` and `onEvent`.

`TLayerStack` keeps layers below overlays:

- Updates and renders run bottom to top.
- Events are dispatched top to bottom; a layer marks an event handled with `setHandled()`.

`TSceneLayer` (`core/layers/TSceneLayer.hh`) runs the current scene:

- **`onAttach`:** calls `startScene(scene())`: the scene's `registerSystems` (once per scene), then the default systems, `bind`, `activate`, and `onSystemsReady()` once.
- **`onUpdate`:** runs `earlyUpdate` → `update` → `computeTransforms` → `lateUpdate` over all systems. When paused (`TSceneManager::setSimulationPlaying(false)`), a system runs only the phases its `pausedPhases()` lists: animation and animated textures keep `update`; the camera and mesh bones keep `lateUpdate`, so the editor viewport stays live. Scripts, physics and audio stop.
- **`onRender`:** runs `computeTransforms` again (overlays may have moved nodes), clears the frame state (`TFrameState::beginPopulate`), runs every system's `populate` in system order, then calls `gpu->render()`.
- **`onEvent`:** while simulating, passes the event to the systems (`TECS::dispatchEvent`) until one marks it handled.

`TSceneLayer::scene()` and `TSceneLayer::system<T>()` are static shortcuts to the current scene and its systems.

## 5. Scenes, nodes and transforms

### TScene

`TScene` (`core/scene/TScene.hh`) is the unpooled root node of a level. It owns:

- `ecs()`: the systems.
- `store()`: a `TLevelStore` that pools every other node and component.
- `resources()`: the scene's `TSceneResourceBag` of textures and audio.

Lifecycle:

- `createNode(name)` makes a pooled node; attach it with `addChild`.
- Override `registerSystems(ecs)` to add the scene's own systems (or a subclass replacing a default); it runs once per scene, before the defaults.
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
- **Live value:** `TSceneNode::worldMatrix()` multiplies local matrices up the parent chain and is always current (`worldPosition()` is its translation). Use it for anything that runs before `computeTransforms` in a frame (physics, scripts in `update`) or after a late edit.
- **Change detection:** `globalVersion()` increments whenever the global matrix is recomputed, parent changes included. Caches use it to detect moves; physics statics do. `addChild` marks the child dirty, so reparenting bumps it too.
- **Decomposition:** `decomposeTRS(mat4)` (`util/math/TDecompose.hh`) returns translation, scale-free rotation and per-axis scale.

### Saving and loading

`TSceneSerializer` (`core/scene/TSceneSerializer.hh`):

- **`saveToFile(scene, assets, path)`** writes JSON: the glTF assets in use, plus the node tree with each node's id, name, transform and components. Transient nodes are skipped.
- **`loadFromFile(scene, assets, gpu, loadQueue, path, opts)`** does the following:
  1. With `m_replaceChildren` (the default), clears the children and the resource bag.
  2. Queues loads for missing glTF assets; this is non-blocking, and mesh/clip refs rebind when the assets arrive.
  3. Rebuilds nodes and components.
  4. Wires `TNodeHandle` fields by node id.
- **`instantiate(scene, assets, gpu, nodeJson)`** builds one node subtree from the same node JSON (`name`, `transform`, `components`, `script`, `children`) and returns its root, unparented. Use it for data-driven prefabs.

Reflected fields of type `nlohmann::json` are passed through as-is, so a def struct can carry raw node JSON for `instantiate`.

## 6. Systems

`TSystem` (`systems/TSystem.hh`) interface; every hook but `matches` is optional:

| Method | When it runs |
|---|---|
| `matches(component)` | Decides which components the system receives. `TTypedSystem<T>` matches by `dynamic_cast`, so derived components reach their base system. |
| `bind(const TSystemContext&)` | At scene start, before components attach (or when added to a bound scene). The context carries `m_scene`, `m_gpu`, `m_assets`, `m_time`, `m_ecs` and `m_audio`. |
| `componentCreated` / `componentDestroyed` | When a matching component is added to or removed from a live scene. |
| `earlyUpdate` / `update` / `lateUpdate` | Per frame, in system order. |
| `populate(TFrameState&, const TPopulateCtx&)` | In `onRender`, after `computeTransforms`, in system order. Append only: the layer clears the frame state once before the first system. The context has the render aspect and the simulation step (`m_simDt`, 0 while paused). |
| `fixedUpdate(dt)` | Once per physics step, before integration; `TPhysicsSystem` drives it. |
| `onEvent(TEvent&)` | Layer events while simulating; marking the event handled stops the later systems. |
| `pausedPhases()` | Phases (`TSystemPhase::Early` / `Update` / `Late`, as a mask) that keep running while paused. Default none. |

`TECS` (`core/ecs/TECS.hh`) holds the systems:

- `addSystem(unique_ptr, order = TSystemOrder::g_game)` inserts by order; equal orders keep insertion order. Added to a bound scene, the system is bound at once and, if the scene is active, receives `componentCreated` for the matching components already attached. A system may add systems mid-phase. One added during `bind()` or while components attach (a `componentCreated`, an `addChild` subtree, scene activation) waits until that finishes, then joins with one replay, so every component reaches it exactly once.
- `getSystem<T>()` throws if the system is missing; `maybeGetSystem<T>()` returns null. Both also find a system still waiting to join.

`TSceneLayer::registerDefaultSystems` adds these if no system of that type (or derived) exists yet, at the `TSystemOrder` (`systems/TSystemOrder.hh`) positions:

| Order | System | Handles | Paused |
|---|---|---|---|
| 100 `g_script` | `TScriptSystem` | `TScriptComponent` | |
| 150 `g_game` | (default for game systems) | | |
| 200 `g_physics` | `TPhysicsSystem` | rigid bodies, colliders, springs | |
| 300 `g_animation` | `TAnimationSystem` | `TAnimatorComponent` | update |
| 400 `g_animatedTexture` | `TAnimatedTextureSystem` | (no components) advances animated textures drawn last frame | update |
| 500 `g_camera` | `TCameraSystem` | cameras | late |
| 600 `g_mesh` | `TMeshSystem` | meshes and skinned meshes | late |
| 700 `g_light` | `TLightSystem` | lights | |
| 800 `g_colorGrade` | `TColorGradeSystem` | `TColorGradeComponent` | |
| 900 `g_sprite` | `TSpriteSystem` | sprites | late |
| 1000 `g_spriteRig` | `TSpriteRigSystem` | sprite rigs | |
| 1100 `g_particle` | `TParticleSystem` | particle emitters | |
| 1200 `g_audio` | `TAudioSystem` | audio | |

Each phase iterates the systems in this order, so scripts run before physics in `update`, and physics writes interpolated poses at the end of its own `update`. A script that needs this frame's physics result (for example a follow camera) should read it in `lateUpdate`. Populate follows the same order and only appends, so a game system's lights, sprites or draw calls survive the built-in systems. The camera fills view / projection at `g_camera`: a system that reads this frame's camera matrices in `populate` (culling, billboards) needs an order after `TSystemOrder::g_camera`.

## 7. Components

Engine components and their serialized type keys:

| Component | Type key | System | Notes |
|---|---|---|---|
| `TCameraComponent` | `camera` | Camera | Perspective (`m_fov`, vertical radians) or orthographic (`m_orthoHalfHeight`). Among active cameras the highest `m_priority` renders, then the lowest node id. |
| `TLightComponent` | `light` | Light | `Point`, `Directional`, `Spot`, `Ambient`. Ambient lights only add `color × intensity` to the ambient term. |
| `TMeshComponent` | `mesh` | Mesh | Borrows a mesh and material from a `TGpuAsset`; optional bag texture overrides. |
| `TSkinnedMeshComponent` | `skinnedMesh` | Mesh | Adds `m_joints`; bone matrices are computed in `TMeshSystem::lateUpdate`. |
| `TAnimatorComponent` | `animator` | Animation | Clip playback, crossfades, optional state machine. |
| `TSpriteComponent` | `sprite` | Sprite | World-space billboard sprite. |
| `TSpriteRigComponent` | `spriteRig` | Sprite rig | Cut-out sprite animation from a JSON rig. |
| `TParticleEmitterComponent` | `particleEmitter` | Particle | GPU particles. |
| `TAudioComponent` | `audio` | Audio | Clip from the scene bag; spatial or 2D; plays on a named bus. |
| `TRigidBodyComponent` | `rigidBody` | Physics | Dynamic or kinematic body. |
| `TColliderComponent` | `collider` | Physics | Sphere, box (OBB), capsule, cylinder; trigger and contact-report options. |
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
- **`Reflect::editFields(obj)`:** ImGui widgets for scalar (including `uint16_t`), enum, vector, color and node-handle fields. Nested aggregates are not drawn; call it on them directly.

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

Each entry records its exact C++ type (`m_typeIndex`), so a derived component saves under its own key, not its base's, and an unregistered subclass has no entry. `TComponentRegistry::infoOf(component)` finds the entry by type index, `typeOf` its key.

The entry also drives the editor: in editor builds (`TOMOS_HAS_EDITOR`, set with `TOMOS_BUILD_EDITOR`) `m_editFields` draws the reflected fields (base classes first, so a subclass of `TCameraComponent` shows the camera fields too) and runs `onLoaded()` after an edit; runtime-only builds leave it empty and compile no ImGui into these paths. `m_collectAssets` names the `TAssetSystem` assets a component uses, for the asset list a scene save writes; `makePodComponent` sets it for every type derived from `TMeshComponent` or `TAnimatorComponent`. The inspector uses a hand-written editor for the built-in types and scripts (the script's registered fields), then `m_editFields`; an unregistered sprite subclass (`TSpriteInstancesComponent`) shows the sprite editor as "sprite (instances)".

## 9. Scripts

`TScript` (`systems/script/TScript.hh`) is gameplay code attached through a `TScriptComponent`.

- **Hooks:** `onAttach`, `onStart`, `onDetach`, `earlyUpdate`, `update`, `lateUpdate`, `fixedUpdate`, `onEvent`.
- **`node()`** returns the owning node and **`scene()`** its scene; both throw if called before `onAttach`.

```cpp
class Spinner : public Tomos::TScript
{
public:
    float m_speed = 1.0f;  // public fields are saved and editable
    void  update( float p_dt ) override { node().m_transform.setRotation( /* ... */ ); }
};

Tomos::TScriptRegistry::get().registerType<Spinner>( "Spinner" );
node.addComponent( Tomos::TScriptComponent::make<Spinner>() );
```

- `registerType<T>(name)` registers the factory, field save/load and, in editor builds, the inspector widgets, and records `T`'s name, so `TScript::typeName()` returns it without an override.
- A script whose type was not registered has an empty name and is skipped on save.
- `TScriptUtils::findScript<T>(node)` and `requireScript<T>(node)` find a script instance on a node.

Order:

1. `onAttach` runs as soon as the component is added to a live scene, including during a scene load, and again after a reparent (`onDetach` then `onAttach`).
2. `onStart` runs once per script lifetime (a reparent does not repeat it), at the start of the next simulated frame, before the script's first phase call. Every script attached earlier has had `onAttach`, so look other scripts and components up here instead of relying on attach order. Starts wait while the simulation is paused.
3. The phases follow each frame. `fixedUpdate` runs once per physics step, `onEvent` for layer events while simulating (a handled event stops later scripts).

A script destroyed during a phase is skipped for the rest of it; one attached during a phase joins from the next frame.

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
- **`resolveTexture` / `bindTexture` / `releaseTexture`:** static or animated textures (GIF, animated WebP, video through FFmpeg) referenced by a `TBagAnimatedTextureRef` (path, loop, playing, speed).
- **`markTextureUsed(image)`:** called from populate for every texture drawn; see [DEVELOPING: Animated textures](DEVELOPING.md#animated-textures-gif--webp--video).
- **`getOrCreateClip(path, name)`:** audio clips.
- **`clear(gpu)`:** retires every GPU image and bumps the generation.

`TMeshPrimitives::makeBox`, `makePlane` and `makeUVSphere` build simple meshes. `boxAsset(gpu, assets, name, materialDesc)` and `sphereAsset(...)` register a box or sphere with one material as a named asset (or return the existing one), so mesh components using it save and load by name.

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

`TFrameState` (`gpu/vulkan/TVkPass.hh`) is rebuilt every frame: `beginPopulate()` clears it, then every `populate()` appends. It holds:

- camera matrices, `m_near` / `m_far`, `m_time` / `m_dt`
- `m_drawCalls`, `m_instances` and `m_bones`
- `m_lights` and `m_ambient`; `m_shadowSlotsUsed` counts the shadow-map layers handed out (a system adding a shadowed light takes its layers from there)
- `m_sprites` and `m_spriteBatches`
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
   - Mesh casters are culled per layer against that layer's light frustum. Only meshes cast shadows.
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

- **`Forward`:** PBR shading (`forward.vert` / `forward.frag`, skinned variants), built in.
- **Registered:** `renderer->registerMeshTechnique( TMeshTechniqueDesc{ name, vertSpv, fragSpv, skinnedVertSpv, opaque, blend } )` builds a game technique's pipelines (outside an open frame) and returns its id; the same name returns the same id, and `findMeshTechnique(name)` looks one up. Techniques share the forward layout: set 0 scene, set 1 material (storage data at binding 5), set 2 the bindless table.

### Bindless texture table

`TVkTextureTable` (`gpu/vulkan/TVkTextureTable.hh`) is one descriptor set with an array of up to 4096 sampled textures.

- `renderer->textureSlot(image)` returns a slot. Slot 0 is the default texture, which is also what you get when the table is full.
- Freed slots are recycled once no frame in flight can read them.
- Sprites, mesh techniques that index textures from data, and the canvas UI use this table.

### Sprites

`TSpriteComponent` fields:

| Field | Meaning |
|---|---|
| `m_mode` | Billboard mode: `Spherical`, `Cylindrical` (upright) or `Fixed`. |
| `m_size`, `m_color`, `m_uvMin` / `m_uvMax`, `m_rotation` | Quad size, tint, UV range and rotation. |
| `m_flipbook` | Sheet animation: `m_columns` × `m_rows` frames over the UV range, `m_frameCount` of them (0 = off) at `m_fps`, looping or holding the last; `m_phase` offsets the clock. Computed from the frame clock, so it stops while paused. |
| `m_pivot` | Point of the quad placed on the node position, in billboard space: `(0.5, 0.5)` centre (default), `(0.5, 0)` bottom centre for things standing on the ground. Rotation turns about it. |
| `m_alphaMode` | `Cutout` (depth-written, drawn with opaques, alpha-to-coverage under MSAA) or `Blend` (sorted, no depth write). |
| `m_lit` | Off (default): texture × tint. On: texture × the light it receives (ambient, clustered lights, shadow maps) with no angle term, so painted shading is kept; directional lights count as much as they light the ground (their elevation), point and spot lights fully. |

Sprites never cast shadows.

`TSpriteInstancesComponent` is a `TSpriteComponent` drawn at many node-local positions (`setPositions`). The inherited fields are the shared style. The batch is rejected as a whole by its bounds, then each copy is culled like a dynamic sprite. Use it for scattered decoration instead of a node per copy. It is never saved, so keep it on a transient node and rebuild it after a load.

`TSpriteRigComponent` plays a JSON rig (`TSpriteRigAsset`):

- **Parts:** body-part images per facing (`Down`, `Side`, `Up`; `Side` is mirrored for the other direction), animated by clips of per-part keys. A rig with no `down` or `up` poses at all is side-only: it is always drawn in profile, mirrored toward its heading.
- **Facing:** `m_heading` is the world XZ direction the character faces; each frame the drawn facing is picked from it and the camera, so it stays right while the camera turns. With `m_faceMovement` (default) the system turns `m_heading` toward the node's movement.
- **Look:** `m_mode` (billboard mode, default `Cylindrical`) and `m_lit` work as on sprites; parts never cast shadows.
- **Poses:** each facing gives `image`, `pivot`, `offset`, `layer`, and optionally `size` (world units; required for a part with no image) and `rot` (radians, added to the clip's rotation). A part with no image is an empty slot until it is skinned.
- **Skins:** `m_skins` maps a part name to a `TRigPartSkin` (image, UV rect, `m_visible`): it replaces the part's image (or fills an empty slot) without editing the rig, e.g. a held item or a hat; `m_visible = false` hides the part. Skins are runtime state and are not saved.
- **Hot reload:** rig files are polled for changes every 0.5 s.
- **API:** `play(clip)` switches clips.

### Lights and shadows

`TLightSystem::populate`:

- writes up to 128 lights;
- assigns shadow-map layers from the 16 available, in node-id order;
- logs once when the light cap or the shadow layers run out.

Units: a white light of intensity 1 shining straight onto a surface returns its full albedo (diffuse has no 1/π; specular is scaled by π to keep the ratio).

Shadow maps (`util/math/TDirShadow.hh`, `TPointShadow.hh`, `shaders/common/shadow.glsl`):

- **Directional:** 4 cascades covering up to 280 view units, fading out over the last 15%. Each cascade is the bounding sphere of its frustum slice, so its texel size never changes while the camera moves or turns, and the map is snapped to whole texels in a light space anchored at the world origin. Casters up to 200 units toward the light beyond a cascade still land in it.
- **Point:** 6 faces, each slightly wider than 90 degrees so the filter footprint near a face edge stays inside that face.
- **Spot:** one perspective layer built from the outer cone.
- **Filtering:** 3×3 bilinear PCF; neighbouring cascades cross-fade over 12% of a cascade's depth.
- **Bias:** receivers are pushed off their surface by about one shadow texel along the normal and toward the light, measured in world units where the receiver is (per cascade, or per distance for point and spot). The bias is therefore the same in every cascade and at any camera distance.

### Post processing

The post stack (`renderer->postStack()`) runs `TPostFog` (off by default), `TPostBloom` (dual Kawase), then `TPostTonemap`.

Each effect derives from `TPostEffect` (`onResize`, `releaseTargets`, `record`, `m_enabled`). Effects read `ctx.m_hdr`, write `ctx.m_hdrOther`, then call `swapHdr()`. `add(effect)` inserts before the tonemap, which always runs last; `addBefore<T>(effect)` before the first effect of type `T`. An effect added after the stack was sized (game code, any time after `initGpu`) is sized at once.

### Render hooks

`renderer->addRenderHook( TRenderStage, unique_ptr<T> )` (`gpu/vulkan/renderer/TRenderHook.hh`, `T` derived from `TRenderHook`) records custom draws inside the forward pass, `AfterOpaque` (after opaque meshes and cutout sprites) or `AfterTransparent` (before the pass ends), and returns the hook as `T&`. `onTargetsChanged(TRenderTargetInfo, pipelinesChanged)` runs on add and whenever the targets change (formats `g_kHdrFormat` / `g_kDepthFormat`, sample count, extent, forward layout, scene set layout); `pipelinesChanged` is false when only the extent changed, so a hook rebuilds pipelines only on true. `record(cmd, TRenderHookCtx)` gets the frame index, frame state, scene set and extent. The renderer owns hooks until `removeRenderHook(hook)` (outside an open frame; waits for the device, then calls `destroy()`) or its own end, which calls `destroy()` too.

`TPostTonemap` applies exposure, a neutral curve (identity up to 0.8, then a soft shoulder toward 1, so albedo under full light keeps its painted value), then in sRGB space lift/gamma/gain, contrast, saturation and tint, then a vignette.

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
  - Drawing calls: `rect`, `image`, `imageRotated`, `nineSlice` and `text`. Colors are sRGB, like textures. `nineSlice` margins are texture pixels, drawn `borderScale` times as wide (default 1), so frames keep their look at any UI scale.
  - `TFont::load(gpu, path, pixelHeight, ranges = g_kLatinDefault)` bakes the given code point ranges from a TTF (default: printable Basic Latin, Latin-1 and Latin Extended-A, so č, š, ž) into a 512 atlas that doubles up to 2048 as needed. Text is UTF-8; code points the font lacks advance like a space, and the load log reports how many were missing.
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
  - `m_lockRotation` gives infinite inertia, so contacts never turn the body (upright characters).
  - Editing the node transform directly is detected and treated as a teleport.
- **Kinematic** bodies follow their node.
- **Colliders with no rigid body** are static.

Forces follow the per-frame rule in [DEVELOPING: Physics](DEVELOPING.md#forces-per-frame). Each step first calls `fixedUpdate` on every system.

Colliders (`TColliderComponent`):

- **Shapes:** `Sphere`, `Box` (oriented), `Capsule` and `Cylinder`. Sizes are local and scaled by the node's world scale.
- **Filtering:** `m_layer` / `m_mask` bits. Two colliders interact only if each one's layer is in the other's mask. The engine defines `TPhysicsLayer::g_default` (bit 0) and `g_all`; games define bits with `TPhysicsLayer::bit(n)` and name them for the inspector with `TPhysicsLayerNames::get().setName(layerBit, name)` (a single-bit mask; `name(layerBit)` reads it).
- **Events:** `m_onCollision(const TCollisionEvent&)` receives `TCollisionPhase::Enter`, `Stay` and `Exit` with the other node, a trigger flag, and the contact normal (toward the receiver) and point. Trigger overlaps always report; `m_isTrigger` also skips the collision response. Solid contacts report when either collider sets `m_reportContacts`. `addCollisionListener(fn)` returns a `TCollisionListenerId` for `removeCollisionListener(id)`; listeners see every reported pair, and may add or remove listeners from inside a callback (an added one sees the next event).

Queries:

- **`raycast(ray, maxDist, mask, ignore)`:** nearest hit (node, collider, point, normal, distance). Triggers count; colliders containing the ray origin, and `ignore`, do not. Statics are walked through the grid along the ray, movers tested at their simulated pose.
- **`overlapSphere(center, radius, mask)`:** colliders overlapping the sphere, as a span into a buffer the next call reuses.
- Both see static colliders as of the last physics update.

The shape maths (narrowphase and ray tests) is in `systems/physics/TPhysicsShapes.hh` (`Tomos::PhysicsShapes`).

Broadphase:

- **Movers** go into a per-step spatial hash (`m_broadphaseCellSize`, default 2). Queries keep a cached list of them.
- **Statics** sit in a cached 8-unit grid that is rebuilt only when a static collider is cached for the first time, removed, moved, resized or turned into a mover; its cells keep their capacity. Static pairs are never tested against each other.
- **Reported pairs** persist across steps: a pair enters once, stays while each step sees it and exits on the first step that does not, so steady contact allocates nothing.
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

`TAudioDevice` (`systems/audio/TAudioDevice.hh`, `app.audio()`) owns the miniaudio engine, a decoded-clip cache by path, the mix buses and every voice, so it all outlives scene switches.

- **Clips:** `preload(path)` decodes into the cache. `trimClips()` drops cached clips no live voice plays; `TSceneManager` calls it on every scene switch. While `setWarnOnDecode(true)` (the application sets it while the simulation plays) a decode on first use warns once.
- **Buses:** `createBus(name, parent = g_kMasterBus)` (idempotent by name) returns a `TAudioBusId` (an enum class); `findBus`, `setBusVolume`, `busVolume`. Only the master bus exists by default; config `masterVolume` sets it.
- **One-shots:** `playOneShot(clip, { position?, volume, pitch, bus })`, fire and forget; finished ones are reclaimed by `tick()` (once per frame from `TApplication`), and past `m_maxOneShots` (32) the oldest is cut. Positioned one-shots attenuate linearly like emitters.
- **Streams:** `playStream(path, { volume, looping, bus })` returns a handle; streamed from disk and kept until `stop(handle)` or its end, across scene switches. `setVolume(handle)`, `isPlaying(handle)`.
- **Listener:** `updateListener(position, forward, up)`; `TAudioSystem` drives it from the active camera in `lateUpdate`, with Y up.

`TAudioSystem` plays the scene's emitters through the device. `TAudioComponent` fields and calls:

| Member | Meaning |
|---|---|
| clip ref | A clip from the scene bag, by path and name. |
| `m_volume`, `m_pitch` | Volume and pitch. |
| `m_minDistance`, `m_maxDistance` | Linear attenuation range; the voice stops beyond it. |
| `m_looping` | Loop playback. |
| `m_spatial` | Positioned at the node, or 2D when false. |
| `m_bus` | Bus name, empty for master; resolved when the component is registered. |
| `m_playOnStart` | Start playing when the component starts. |
| `play(restart)`, `stop()` | Playback control. |

## 16. Input

`TInput` (`core/input/TInput.hh`) polls GLFW directly:

- **Keys and mouse buttons:** `keyDown`, `keyPressed(key, wasDown)` (rising edge; keep `wasDown` per caller), `mouseButtonDown`, `mouseButtonPressed`.
- **Mouse:** `mousePosition`, `mouseDelta` (reset each frame in `beginFrame`), `discardMouseDelta`.
- **Gamepad:** `gamepadPresent`, `gamepadButtonDown/Pressed` and `gamepadAxis` (with a deadzone).

Every query takes an optional `BlockFn`. When it returns true the input reads as released; pass `TImGuiBackend::ioBlocksGameInput` so UI focus blocks gameplay.

`TActionMap` (`core/input/TActionMap.hh`) maps named actions to bindings:

- **Actions:** `action(name)` returns a dense `TActionId` (an enum class), created on first use; `find(name)` only looks.
- **Bindings:** `bindKey`, `bindMouseButton`, `bindGamepadButton`, `bindGamepadAxis` and `bindKeyAxis` (key pairs) by id. `bindings()` / `setBindings()` exchange a reflected `TActionBindings`, so bindings can live in a config section.
- **Contexts:** a bit mask (`TInputContext::g_gameplay`, `g_ui`, `g_any`, game bits from `user(n)`); a binding applies while its contexts overlap `setActiveContexts(mask)`, so several can be active.
- **Polling:** `poll(window)` once per frame samples every action; `setBlock(fn)` makes everything read as released while `fn` returns true. Edges follow the raw device state.
- **Queries:** `down`, `pressed`, `released` and `value`, by id (O(1)) or by name. Digital bindings are OR'd; analog contributions are summed and clamped to [−1, 1].

Window events (`core/events/`) reach layers through `onEvent` (and systems / scripts while simulating). Use `TEventDispatcher::dispatch<T>(fn)` to handle a specific type. Besides close, resize, key, mouse and scroll there are `TCharEvent` (typed text, one code point), `TWindowFocusEvent`, `TFileDropEvent` (paths valid during dispatch) and `TGamepadConnectionEvent`. A game event derives from `TEventOf<TMyEvent>` (or `TEventOf<TMyEvent, TSomeBase>`), which supplies its type id (`staticType()`, no RTTI) and name; it still overrides `getCategoryFlags()` unless the base does, and is raised with `TApplication::get().dispatchEvent(e)`:

```cpp
class TMyEvent : public TEventOf<TMyEvent> { public: [[nodiscard]] int getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); } };
```

## 17. Utilities

| Area | API |
|---|---|
| Logging (`util/logger/TLogger.hh`) | `TLOG_INFO()`, `TLOG_WARN()`, `TLOG_ERROR()` stream a line; `TLOG_DEBUG()` compiles out when `TOMOS_DEBUG` is 0; `TLOG_WARN_ONCE()` warns once per call site. |
| CLI (`util/cli/TCliArgs.hh`) | `addFlag`, `addOption` (string / int / unsigned), `parse(argc, argv)` (`--opt value`, `--opt=value`, bundled short flags), `helpRequested()`, `helpText()`. |
| Time (`util/time/TTime.hh`) | `dt()` (0 while paused), `realDt()`, `elapsed()`, `fixedDt()` / `setFixedDt()`, `setPaused()`. |
| Random (`util/random/TRandom.hh`) | Seeded value-type RNG: `nextInt`/`nextUInt` (inclusive), `nextFloat` ([min, max)), `nextBool(p)`, `shuffle`, `pick(range)` (a random element of a non-empty random-access range). `TRandom::global()` for unseeded use. Not thread-safe. |
| Memory (`util/memory/`) | `TLevelStore` (per-scene node pool and component storage), `THandle` / `TNodeHandle`, `TArena`, and `TFrameAllocator` (`TFrameAllocator::get().arena()` with `TArenaAllocator<T>` for per-frame containers; invalid after the frame). |
| Math (`util/math/`) | `TAABB` (`valid`, `invalid`, `expand`, `transformed`, `corners`), `extractFrustumPlanes`, `aabbIntersectsFrustum`, `sphereIntersectsFrustum`, `perspectiveVk` / `orthoVk` (Vulkan depth 0..1, Y flipped as a whole row, so off-centre volumes are right too), `decomposeTRS`, CSM and point-shadow helpers. `TRay`, `screenToWorldRay(viewProjInv, ndc)` and `worldToNdc(viewProj, p)` (Vulkan NDC), `rayAabb(ray, min, max)` (slab test: entry / exit distances); `TCameraSystem::screenRay(pixel, viewport)` / `worldToScreen` build on them. |
| Strings (`util/hash/`, `util/text/`) | `TStringMap<V>`: `unordered_map<string, V>` with a transparent hash, so `find(string_view)` does not allocate. `decodeUtf8(text, pos)` reads one code point (U+FFFD for invalid bytes). |
| Images (`util/image/TImageLoad.hh`) | `createSampledImageFromFile(gpu, path, filter, addr)`: sRGB (`RGBA8Srgb`), so shaders read linear color. |
| Profiling (`util/profile/`, Debug only) | `TOMOS_PROFILE_SCOPE(name)`, GPU pass timestamps, frame analytics, and `TOMOS_HEAP_PROBE(label)` for the heap allocations (count and bytes) the calling thread makes inside a scope. |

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
| Bones per skin / per frame | 128 / 16,384 |
| Physics steps per frame | 8 |
