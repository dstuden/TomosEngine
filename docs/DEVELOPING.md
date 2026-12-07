# Developing with Tomos

This guide explains how Tomos is put together and how to extend it — new scenes,
components, materials, shaders, lights, and overlays.

Wire Tomos into your game with `add_subdirectory` — copy
[`docs/examples/MyGame.CMakeLists.txt`](examples/MyGame.CMakeLists.txt) and see the root
[README.md](../README.md). This doc covers the engine internals you then build on.

---

## Mental model

Tomos is **not** a black-box “engine that draws things.” It is three layers:


| Layer                          | Owns                                               | You usually…                                         |
| ------------------------------ | -------------------------------------------------- | ---------------------------------------------------- |
| **Game** (your app) | Scenes, scripts, lights, camera, assets            | Subclass `TSceneLayer`, spawn nodes                  |
| **ECS / systems**              | Components + per-frame population of `TFrameState` | Add components/systems                               |
| **Vulkan backend**             | Device, swapchain, `TVkClusteredRenderer`          | Change shaders / pipelines when you need new visuals |


Data always flows **one way** each frame:

```
Game logic (scripts, transforms) + editor overlay onUpdate
        ↓
TVkGpu::startFrame             (upload previous TFrameState → GPU buffers)
        ↓
TSceneLayer::onRender          (beginPopulate clears TFrameState, every system's populate appends, then gpu->render)
        ↓
TVkClusteredRenderer::render   (shadow → cluster cull → forward+sprites → particle sim+draw → HDR)
        ↓
TPostStack                     (fog / bloom → tonemap → swapchain or editor scene color)
        ↓
UI overlays (TUiLayer: ImGui into the same command buffer)
        ↓
TVkGpu::endFrame               (present)
```

If you remember only one rule: **the renderer only sees `TFrameState`.**  
Systems fill that struct in `onRender`. `TVkGpu::render()` then uploads those
buffers on the same frame (host memcpy into the current FIF slot) before
recording. There is no intentional one-frame CPU→GPU lag on draw lists.

---



## Memory lifetimes

Tomos buckets CPU memory by lifetime. Do not mix buckets — a level pointer into
frame memory is a use-after-rewind bug.


| Bucket        | Owner                             | Free strategy                      | Typical contents                                    |
| ------------- | --------------------------------- | ---------------------------------- | --------------------------------------------------- |
| **Permanent** | App / heap                        | Explicit free / shutdown           | `TApplication`, GPU device, asset registry          |
| **Level**     | `TScene::store()` (`TLevelStore`) | `clear()` on scene switch / unload | Scene nodes (pooled handles), components            |
| **Frame**     | `TApplication::frameAllocator()`  | Rewind at end of each `run()` tick | Physics/mesh/sprite scratch, DFS stacks, blend sort |




### Frame arena contract

1. `TApplication::run` calls `m_frameAllocator.beginFrame()` at the start of each
  tick and `endFrame()` after present / window update — the **single rewind point**.
2. Pointers from `TFrameAllocator::arena()` are valid only until that rewind. Under
  ASan (`-fsanitize=address`) the arena poisons rewound memory and blocks a
  `TArenaVector` grows out of, so a stale read is reported with both stacks. Debug
  builds without ASan fill rewound bytes with `0xDD`.
3. Prefer `TArenaVector<T>` / `TArenaAllocator` for per-tick STL scratch, or sticky
  member containers that `clear()` and retain capacity (physics hash maps).
4. In `TOMOS_DEBUG`, `TOMOS_HEAP_PROBE("label")` counts the `operator new` calls and
  bytes made by the current thread inside the scope (Debug replaces global
  `operator new`/`delete` with thread-local counting versions, except under ASan).
  Other threads (driver, asset loads) never leak into a probe. `[FrameMem]` logs when
  probed scopes allocate more than 64 KiB in a frame; routine arena use is in the
  Performance panel.
5. Code that only runs inside the tick (ECS `populate`, physics, render recording)
  uses `TFrameAllocator::get()` and may assert without an application. Scene-graph
  queries (`findById`, `findByName`, `computeTransforms`) use `current()` with a heap
  fallback so tooling and tests can call them outside a frame.



### Level store / scene nodes

- Create nodes with `scene.createNode("Name")` — never `make_shared<TSceneNode>`.
- Tree edges and component lists are raw pointers owned by the level store.
- Prefer `emplaceComponent<T>(...)`; heap factories use `addComponent(unique_ptr)`.
- `TSceneManager` still holds `shared_ptr<TScene>` for the scene root object itself;
children live in the scene’s `TLevelStore`.
- Pooled nodes have **stable addresses** until destroyed; a `TNodeHandle` detects a
  destroyed node (`store.getNode(handle) == nullptr`).
- `removeChild` only detaches — the node stays alive in the store. To free a node
  and its subtree use `scene.store().destroyNode(node.handle())` (the hierarchy
  panel does this). `clearChildren()` destroys all pooled children.
- Removed components return their slot to a per-size freelist, so add/remove churn
  does not grow the level arena.
- `TLevelStore::topologyVersion()` bumps on node create/destroy and on
  `addChild`/`removeChild`. Anything that caches `TSceneNode*` (animator joint
  cache, skinned joints) rebuilds or re-validates against it — never keep a raw
  node pointer across frames without doing the same.
- On `switchPoint` / shutdown `TScene::clearLevel()` deactivates, destroys every
  node and component and resets the store in bulk.

### Destroy / lifetime checklist

1. **Free nodes with `store.destroyNode(handle)`** — `removeChild` only detaches;
   orphans stay alive until destroy / `clearChildren` / `clearLevel`.
2. **Destroy is post-order** (leaves first) so children never observe a freed
   `m_parent` mid-walk.
3. **Prefer handles across frames** — `store.getNode(handle)`; skin joints use
   `TSkinJoint::liveNode` / `resolve`. Raw `TSceneNode*` / `TComponent*` are
   observers that die under you.
4. **Bag texture borrows** — sprites / particles / mesh overrides call
   `releaseTexture` in `componentDestroyed`. On bag `generation()` bump, systems
   null leftover borrows (images already retired).
5. **Mesh/clip asset borrows** — `TMeshComponent::rebind` / animator `rebind` run
   from populate when `assets.generation()` mismatches; null on failed resolve.
6. **Scene switch / reload order** — `waitIdle` → destroy components (releases
   borrows) → `resources().clear(gpu)` → (optional) new scene. Do not clear the
   bag while components still hold `TVkImage*`.
7. **Editor** — resolve `TScene` / bag from `sceneManager()` each UI tick; selection
   clears on switch.
8. **GPU** — retire ring for destroyed buffers/images/sets; per-FIF shadows,
   particle SSBOs, bloom mips, HDR/depth, sceneColor; material UBOs are per-FIF;
   animated textures fence-gate `updateImage` so in-flight frames keep sampling
   prior contents; upload batches signal semaphores that render waits on.

Async glTF decode runs on a worker; GPU upload + registry happen on the main thread
during `TAssetLoadQueue::tick(scene)` — workers never touch the frame or level
arenas. `tick` does **not** spawn nodes; call `instantiate(handle, scene, parent)`
(or `TGpuAsset::instantiate`) any number of times after Ready.

GPU resources stay on their own rules (upload ring, particle freelist, soft caps in
`TRenderLimits.hh`) — not CPU arenas.

---



## Architecture graph

```mermaid
flowchart TB
  subgraph App["Your game"]
    SA[YourApp / TApplication]
    SL[TSceneLayer subclass]
    UL[TUiLayer subclass - overlay]
    SN[TSceneNode tree]
  end

  subgraph ECS["ECS"]
    SCR[TScriptSystem]
    PHYS[TPhysicsSystem]
    ANIM[TAnimationSystem]
    ATEX[TAnimatedTextureSystem]
    CAM[TCameraSystem]
    MESH[TMeshSystem]
    LIT[TLightSystem]
    SPR[TSpriteSystem]
    PAR[TParticleSystem]
    AUD[TAudioSystem]
    FS[(TFrameState)]
  end

  subgraph UI["UI backends"]
    IMB[TImGuiBackend]
  end

  subgraph GPU["Vulkan"]
    VK[TVkGpu]
    CR[TVkClusteredRenderer]
    SH[shadow.vert]
    CC[cluster_cull.comp]
    FW[forward / skinned.vert + forward.frag]
    SP[sprite.vert / sprite.frag]
    PT[particle_sim.comp + particle.vert/frag]
    PS[TPostStack fog bloom tonemap]
  end

  SA --> SL
  SA --> UL
  UL --> IMB
  SL --> SN
  SN --> SCR
  SN --> PHYS
  SN --> ANIM
  SN --> ATEX
  SN --> CAM
  SN --> MESH
  SN --> LIT
  SN --> SPR
  SN --> PAR
  SN --> AUD
  CAM --> FS
  MESH --> FS
  LIT --> FS
  SPR --> FS
  PAR --> FS
  CAM -.-> AUD
  FS --> VK
  VK --> CR
  CR --> SH
  CR --> CC
  CR --> FW
  CR --> SP
  CR --> PT
  CR --> PS
  IMB --> VK
```



> Physics never writes `TFrameState` — it only updates node transforms (fixed timestep).



## One frame, step by step

Exact order inside `TApplication::run` (frame `dt` comes from `TTime`,
wrapping `glfwGetTime`; use `TApplication::get().time()` for `dt` / `elapsed` /
`fixedDt` / pause):

```mermaid
sequenceDiagram
  participant W as TWindow
  participant T as TTime
  participant L as Layers (onUpdate)
  participant O as Editor overlay (onUpdate)
  participant FS as TFrameState
  participant G as TVkGpu
  participant R as TVkClusteredRenderer

  T->>T: tick (glfwGetTime → dt / elapsed)
  W->>W: flushPendingWindowMode (if queued)
  Note over W,G: resize → noteSurfaceResized when FB gt 0
  L->>L: earlyUpdate → update(dt) → computeTransforms → lateUpdate
  Note over L: systems in TSystemOrder: scripts, physics (fixed steps), animation…
  G->>G: startFrame (rebuild swapchain if dirty / FB drift)
  O->>O: TUiLayer onUpdate → onUi (gizmo / inspector edit locals)
  Note over O: ImGui NewFrame after swapchain matches GLFW
  L->>L: onRender → computeTransforms again
  L->>FS: ECS populate (camera, mesh, light, sprite, particle, game systems)
  Note over L,FS: picks up same-frame editor TRS edits
  L->>G: gpu.render()
  G->>R: shadow / cluster / forward+sprites / particles / post
  O->>O: TUiLayer onRender → UI into same cmd buffer
  G->>G: endFrame (submit + present)
```



Window mode is **deferred**: `setWindowMode` only queues; apply runs at the start
of the next frame (`Windowed` / `Borderless` / `Exclusive`). Apply does **not**
call `glfwPollEvents` or synthesize resize events. `TWindowResizeEvent` from the
normal poll, or a successful flush with a valid FB, call `TVkGpu::noteSurfaceResized()`.
On `startFrame`, if the dirty flag is set **or** the GLFW framebuffer size no longer
matches `m_extent`, the swapchain rebuilds (never at 0×0; prefers GLFW size when
surface caps are stale). Present/`acquire` `OUT_OF_DATE` / `SUBOPTIMAL` still
rebuild as a fallback.

**Present policy** (`fifo` / `mailbox` / `immediate` in config) selects
`VkPresentModeKHR` with fallbacks. Orthogonal to window mode.
`TRenderDestination` is where the post stack tonemaps for the primary view — swapchain
by default, or a custom offscreen image (`m_sampleAfterTonemap` for ImGui sampling).
`tonemapTargetsSwapchain()` drives UI compositing (LOAD vs CLEAR on the swapchain).

Overlay `onUpdate` (ImGui) runs **after** `startFrame` so `DisplaySize` matches
the rebuilt swapchain.

### What each stage reads/writes


| Stage                            | Input                                                                     | Output                                              |
| -------------------------------- | ------------------------------------------------------------------------- | --------------------------------------------------- |
| Scripts                          | Input, `dt`                                                               | Forces / impulses on rigid bodies, node locals      |
| Physics (fixed `1/60`)           | Forces, colliders                                                         | Body positions → `TTransform` translation           |
| Animation                        | `dt`, clips                                                               | Joint locals                                        |
| `computeTransforms`              | Dirty nodes                                                               | Cached global matrices                              |
| Mesh lateUpdate                  | Skinned joints                                                            | `m_boneMatrices`                                    |
| Editor UI (overlay)              | Mouse / ImGui                                                             | Node locals (gizmo / inspector)                     |
| `computeTransforms` (pre-render) | Dirty from UI                                                             | Cached globals again                                |
| `TCameraSystem::populate`        | Active camera node                                                        | View / proj / near / far                            |
| `TMeshSystem::populate`          | `TMeshComponent`s                                                         | `m_instances`, `m_drawCalls`, `m_bones`             |
| `TLightSystem::populate`         | `TLightComponent`s                                                        | `m_lights` (+ shadow slot / light VP)               |
| `TSpriteSystem::populate`        | `TSpriteComponent`s                                                       | `m_sprites`, `m_spriteBatches` (cutout, then blend) |
| `TParticleSystem::populate`      | `TParticleEmitterComponent`s                                              | `m_emitters`, `m_particleDt`, `m_particleTextures`  |
| `startFrame`                     | `TFrameState`                                                             | GPU UBO / SSBOs                                     |
| Shadow pass                      | Lights with `m_shadowLayerCount > 0`, draws with `m_castShadow`           | Depth array layers                                  |
| Cluster cull                     | Lights + view frustum params                                              | Per-cluster light lists                             |
| Forward pass                     | Draws + materials + cluster lists + shadows                               | HDR color + depth                                   |
| Post stack                       | HDR + depth                                                               | Tonemapped LDR (swapchain or editor scene color)    |


Source of truth for the shared CPU↔GPU types:

- [src/Tomos/gpu/vulkan/TVkPass.hh](../src/Tomos/gpu/vulkan/TVkPass.hh)



### Two ways data reaches the GPU


| Path                   | Used by                                                                                  | Cost                                                     |
| ---------------------- | ---------------------------------------------------------------------------------------- | -------------------------------------------------------- |
| Host-mapped `memcpy`   | Per-frame UBO / SSBOs in `uploadFrameState` (instances, lights, sprites, bones)          | A `memcpy` into already-mapped memory; no command buffer |
| Transfer command batch | `uploadBuffer` / `uploadImage` / `updateImage` — asset loads and animated-texture frames | A `vkCmdCopy*` recorded into the upload ring             |


The **upload ring** is three `TVkUploadSlot`s (one per frame in flight), each
with its own command buffer, fence, and a fixed 4 MiB persistently mapped
bump-allocated staging buffer. Copies that fit are packed into the ring;
oversized or non-fitting copies use one-shot staging kept in `m_overflow`
until the slot's fence signals (the ring size is never permanently grown).
`beginUploadBatch` claims the current slot, waiting on its fence only if that
slot is still in flight; `endUploadBatch` submits only when work was recorded,
then advances to the next slot. `startFrame` polls fences to drop overflow
early.

Nothing waits for a transfer before rendering because the uploads and the frame's
draws go to the same queue. `uploadImage` / `updateImage` record per-image layout
barriers; when a batch recorded `uploadBuffer` copies, `endUploadBatch` also
records a global `TRANSFER` → vertex-input / index-input / vertex / fragment /
compute memory barrier so those copies are visible to later same-queue work.
(Image layout barriers alone never covered buffer uploads; image-only batches
skip the global barrier.) If you ever submit uploads on a dedicated transfer
queue, that guarantee disappears and you will need a semaphore.
`VkUtil::immediateSubmit` remains the synchronous escape hatch for one-off work
outside the frame loop.

### Transforms — locals, cached globals, `worldMatrix()`

Authoring edits **local TRS**. World pose is available two ways:


| API                  | Cost             | Freshness                 | Use when                                                                |
| -------------------- | ---------------- | ------------------------- | ----------------------------------------------------------------------- |
| `node.worldMatrix()` | O(depth)         | Always current            | Physics (before `computeTransforms`), editor overlays / gizmo / picking |
| `getGlobalMatrix()`  | O(1) after cache | After `computeTransforms` | Mesh / light / camera / sprite / particle populate                      |


Cached globals exist so `populate` can cheaply read hundreds of world matrices.
Physics and the editor run *between* transform passes, so they use
`worldMatrix()`.

`getLocalMatrix()` may rebuild locals without clearing the **global** dirty bit.
Only `updateGlobal` / `computeTransforms` clears it. A single shared dirty flag
used to be cleared by wireframe/physics reads, so the mesh kept a stale
(often unscaled) `getGlobalMatrix()` until the next authoring edit.

**Rule:** after `computeTransforms` in the render path → globals; anywhere else →
`worldMatrix()`.

### Physics vs inspector / gizmo

Order: **physics → editor UI → render populate**.


| Edit                 | Dynamic body (playing)                                                    | Static / no body              | Paused |
| -------------------- | ------------------------------------------------------------------------- | ----------------------------- | ------ |
| **Position**         | Inspector/gizmo `teleportTo` + zero velocity (re-asserted while dragging) | Local write; physics reads it | Free   |
| **Rotation / scale** | Dynamics own world rotation (slerp'd); collider size is `local × scale`  | Free                          | Free   |


Static floors re-read pose each step via `worldMatrix()`, so scale/move sliders
affect contacts on the next sim step.

---



## How to start a game

Minimal skeleton (after `add_subdirectory` + linking `Tomos`):

```cpp
class MyLayer : public TSceneLayer {
public:
    MyLayer() : TSceneLayer("MyGame") {}

    void onAttach() override {
        // Registers script / physics / animation / animated-texture / camera /
        // mesh / light / sprite / particle / audio systems.
        TSceneLayer::onAttach();

        auto* gpu = TApplication::get().gpu();  // already TVkGpu*
        auto  pkg = TGltfLoader::decodeCpu( "assets/level.glb" );
        auto  asset = TGltfLoader::uploadGpu( std::move( pkg ), *gpu );
        TGpuAsset* registered = TApplication::get().assetSystem().registerAsset( asset, gpu );
        if ( registered == nullptr )
            throw std::runtime_error( "failed to register level.glb" );
        if ( TSceneNode* root = registered->instantiate( scene().store(), &scene() ) )
            (void)root;

        // spawn camera, lights, scripts…
    }
};

class MyApp : public TApplication {
public:
    MyApp() : TApplication(TWindowProps{ "My Game", 1280, 720 }) {
        initGpu(
#if TOMOS_DEBUG
            true
#else
            false
#endif
        );
        pushLayer(std::make_unique<MyLayer>());
    }
};

int main(int argc, char** argv) {
    std::string configPath;
    bool fullscreen = false;

    Tomos::TCliArgs args;
    args.addOption("--config", &configPath, "Path to tomos.json");
    args.addFlag("--fullscreen", &fullscreen, "Start borderless fullscreen");

    if (!args.parse(argc, argv) || args.helpRequested()) {
        std::cout << args.helpText(argv[0] ? argv[0] : "game");
        return args.helpRequested() ? 0 : 1;
    }
    if (!configPath.empty())
        Tomos::TPath::setConfigPath(configPath);

    MyApp app;
    // Apply other CLI overrides (e.g. fullscreen) after the app exists if needed.
    app.run();
}
```

`TCliArgs` is a small register-then-parse helper (`util/cli/TCliArgs`). Bind outputs
to locals, parse in `main` before constructing `TApplication`, then apply results
via existing hooks such as `TPath::setConfigPath`. `--help` / `-h` are built in.
Unknown args and missing values fail parse; check `error()` for the message.

Stage runtime data with `tomos_deploy_runtime(MyGame ASSETS …)` so `assets/`,
`shaders/`, and `resources/` sit next to the binary. `TApplication` calls
`TPath::init` so loaders resolve against the asset root (binary dir or
`tomos.json` location) even if cwd differs. See root [README.md](../README.md).

### Compiler / C++26 reflection

Tomos targets **C++26** and uses **P2996 static reflection** (`<meta>`, annotations, expansion statements) for enum↔string helpers, component/script JSON + ImGui field codecs, and registry stubs under `Tomos/util/reflect/`.

`Reflect::saveFields` / `loadFields` / `editFields` walk **public base-class fields first**, then the most-derived type (so `makePodComponent<DerivedCamera>()` picks up base FOV/near/far). Supported field types: scalars, enums, `std::string`, `glm::vec2/3/4` / `quat` / `mat4`, `TNodeHandle`, asset/bag refs (`TMeshAssetRef`, `TClipAssetRef`, `TBagAnimatedTextureRef`, `TBagAudioRef`), nested reflected aggregates, `std::vector<T>`, and `std::unordered_map<std::string, T>`.

**Annotations:** `Skip` (omit), `Flatten` (merge child fields into the parent JSON — used for asset refs so `asset` / `clip` / `texturePath` stay flat), `JsonKey`, UI hints (`UiLabel`, `UiRange`, `Degrees`, `UiColor`, `UiSkip`), `ComponentMeta{ type, label }` for ECS registry identity, and `DataMeta{ type, label }` for **non-component game-state** aggregates.

**Game state (`DataMeta`):** Put inventory, calendars, survival stats, and similar data on scripts (or other reflected owners) as **public** nested aggregates annotated with `DataMeta` (`Reflect::dataMeta<T>()` reads `type`/`label`). They ride the same `saveFields` / `loadFields` path — scalars, enums, strings, glm, handles, `vector` / `string` maps, and nested aggregates. Private members are invisible to Reflect. These are **not** `TComponent`s — keep them out of `components/` / `*Component.hh` naming, and do not invent no-system ECS types just to persist game data.

**Convention:** persist refs publicly; `Skip` GPU/runtime pointers and caches; put post-load fix-ups in a public `void onLoaded()` member (detected automatically and inherited by derived components), or pass a context-taking post-load hook to `makePodComponent` when the bag/GPU is needed. Optional `syncSaveRefs(assets|bag)` fills empty refs from live pointers before save. Public `TNodeHandle` members serialize as stable **node ids**; scene load queues unresolved ids and `TComponentRegistry::wireNodeHandles` binds them, then `wireSkinnedJoints` refreshes joint `m_node` pointers.

Register with `components.registerType(Reflect::makePodComponent<T>())` (optionally `makePodComponent<T>(postLoad)`) — no per-type JSON lambdas. The entry also carries the inspector (`m_editFields`: the reflected field widgets, then `onLoaded()` after an edit so derived state such as a camera's projection follows) and, optionally, `m_collectAssets` (the `TAssetSystem` assets the component uses, for the scene's asset preamble). Entries match the exact C++ type (`TComponentRegistry::infoOf`), so a derived component saves and edits as itself. Scripts: `TScriptRegistry::registerType<T>("Name")` also registers field save/load and inspector widgets; script JSON is `{ "type":"script", "script":"Name", ...fields }`.

| Toolchain | Status |
|-----------|--------|
| **GCC 16+** | Supported. CMake adds `-freflection` via `tomos_build_flags`. |
| **Upstream Clang** | Not supported yet for reflection. Prefer GCC 16+, or the experimental Bloomberg `clang-p2996` fork with `-freflection-latest`. |
| **MSVC** | No public C++26 reflection implementation. |

Host packages and Vulkan/`glslc` notes are in the root [README.md](../README.md).

---



## How to build scenes



### Nodes and components

- A **scene** is a root `TScene` (owned by `TSceneManager`; `TSceneLayer::scene()` accesses it).
- Everything else is a `TSceneNode` with a `TTransform` and zero or more components.
- `node.emplaceComponent<T>(...)` (or `node.addComponent(std::unique_ptr<T>)` for factory-made
  components) registers with the ECS when the scene is active.

Useful components today:


| Component                                  | System             | Purpose                                                  |
| ------------------------------------------ | ------------------ | -------------------------------------------------------- |
| `TCameraComponent`                         | `TCameraSystem`    | Active camera → view/proj                                |
| `TMeshComponent` / `TSkinnedMeshComponent` | `TMeshSystem`      | Mesh + material draw (+ bones)                           |
| `TAnimatorComponent`                       | `TAnimationSystem` | Plays / crossfades glTF clips (+ optional state machine) |
| `TLightComponent`                          | `TLightSystem`     | Point / directional / spot                               |
| `TSpriteComponent`                         | `TSpriteSystem`    | World-space billboard / sprite                           |
| `TParticleEmitterComponent`                | `TParticleSystem`  | GPU additive particle emitter                            |
| `TAudioComponent`                          | `TAudioSystem`     | 2D / spatial sound emitter                               |
| `TRigidBodyComponent`                      | `TPhysicsSystem`   | Dynamic body (fixed-step linear + angular)               |
| `TColliderComponent`                       | `TPhysicsSystem`   | Sphere / OBB / Capsule / Cylinder (layer+mask filter)    |
| `TSpringComponent`                         | `TPhysicsSystem`   | Distance spring-damper (node↔node or world anchor)       |
| `TScriptComponent`                         | `TScriptSystem`    | Per-frame gameplay code (`update(dt)`)                   |


Hierarchy matters: a flashlight parented under the camera moves with it automatically (see your game).

### Camera notes

- Perspective uses `m_fov` (vertical radians); orthographic uses
`TProjection::Orthographic` + `m_orthoHalfHeight`.
- After GLM `perspective` / `ortho`, Tomos flips `proj[1][1] *= -1` for Vulkan
NDC (Y down). Depth is **0 → 1** (`GLM_FORCE_DEPTH_ZERO_TO_ONE` in CMake).
Frustum extraction and fog all assume that convention — do not drop
either without updating `TFrustum.hh` and the post shaders.
- Defaults are near `0.05` / far `1000`
- The active camera is the active `TCameraComponent` with the highest `m_priority` (lowest node id
on a tie, which logs a warning once); `TCameraSystem::activeCamera()` / `activeCameraNode()` name it.
- `TCameraSystem::screenRay( pixel, viewport )` gives the world ray through a pixel (top-left
origin) of a viewport-sized view of the active camera, from its live transform;
`worldToScreen( world, viewport )` maps back, from the camera transform of the last
`computeTransforms` (what populate renders), and is empty behind the camera. Both build on
`util/math/TRay.hh` (`screenToWorldRay`, `worldToNdc`, and `rayAabb` for slab tests).



### Loading a glTF / GLB

```cpp
auto       pkg  = TGltfLoader::decodeCpu( path );
auto       owned = TGltfLoader::uploadGpu( std::move( pkg ), *gpu );
TGpuAsset* asset = app.assetSystem().registerAsset( owned, gpu ); // keeps GPU alive
if ( asset == nullptr ) { /* name clash without p_replace */ }
TSceneNode* root = asset->instantiate( scene().store(), &scene() ); // places the hierarchy
// Or, for a second copy later: asset->instantiate( scene().store(), &parent );
```

`decodeCpu` is Assimp/stb only (worker-safe). `uploadGpu` builds meshes/materials/
textures (mip chain on upload) and retains the node/skin template on `TGpuAsset`
without spawning. `instantiate` (or `TAssetLoadQueue::instantiate`) clones that
template into a `TLevelStore` as `TMeshComponent`s (or `TSkinnedMeshComponent`
when the mesh has bones). Animation clips are stored on `TGpuAsset::m_clips`.
It does **not** create cameras or lights from the file — you add those in code.

Register the package with `TAssetSystem` (stable `m_name` / `m_id` / `m_sourcePath`).
Same-name replace requires `p_replace=true`.
Per-scene sprite/particle textures and audio clips go in `TScene::resources()`
(`TSceneResourceBag`), not the global asset registry.

Ownership contract lives in `systems/asset/TAssetHandles.hh`:

- Components **borrow** mesh/material/clip/image pointers; stores own them.
- Prefer stable refs (`TMeshAssetRef`, `TClipAssetRef`, `TBagAnimatedTextureRef`) on
components so save/load and `rebind()` survive a store `generation()` bump.
- `gpu.missingTexture()` is a device sentinel — the bag never caches it as owned.
- Detach layers before `TAssetSystem::clear()` (already the app teardown order).



### Skeletal animation

Frame `dt` is passed from `TApplication` (`TTime`) → `TSceneLayer` →
`TECS::update(dt)` → `TAnimationSystem` / scripts.

```cpp
auto       pkg  = TGltfLoader::decodeCpu( "assets/character.glb" );
auto       owned = TGltfLoader::uploadGpu( std::move( pkg ), *gpu );
TGpuAsset* asset = app.assetSystem().registerAsset( owned, gpu );
if ( asset == nullptr ) { /* name clash */ }

TSceneNode& root = scene().createNode( "Character" );
auto&       anim = root.emplaceComponent<TAnimatorComponent>();
anim.play( asset->m_clips.front().get() );           // hard cut
anim.crossfadeTo( asset->findClip( "Walk" ), 0.35f );  // blend into Walk
if ( TSceneNode* hierarchy = asset->instantiate( scene().store(), &root ) )
    (void)hierarchy;
scene().addChild( &root );

// Optional Idle → Walk graph (scripts set bools before animation runs):
anim.m_stateMachine.addState("Idle", idleClip);
anim.m_stateMachine.addState("Walk", walkClip);
anim.m_stateMachine.addTransition("Idle", "Walk", "Moving", true, 0.35f);
anim.m_stateMachine.addTransition("Walk", "Idle", "Moving", false, 0.35f);
anim.m_stateMachine.start("Idle");
anim.applyState(*anim.m_stateMachine.findState("Idle"), 0.0f);
// later, from a script: anim.m_stateMachine.setBool("Moving", true);
```

`makeHoldPoseClip(src, "Idle")` builds a single-keyframe Idle from the first
sample of each channel when an asset only has one clip. Morph targets remain
deferred.

Order each frame: scripts → **physics** → **animation** (state machine →
crossfade sample → joint locals) → `computeTransforms` → mesh `lateUpdate`
(bone = jointWorld × invBind) → populate bone SSBO → skinned forward / shadow
pipelines.

Caps: `g_kMaxBonesPerSkin` (128), `g_kMaxBonesPerFrame` (16384). APIs: `play` /
`crossfadeTo` / `stop` / `seek`, plus `m_speed` / `m_looping` /
`m_defaultFadeDuration` and `m_stateMachine` (e.g. Idle↔Walk driven by script
bools).

### Scripts (gameplay without forking the engine)

```cpp
class SpinScript : public TScript {
public:
    void update(float dt) override {
        node().m_transform.m_rotation =
            glm::angleAxis(dt, glm::vec3(0, 1, 0)) * node().m_transform.m_rotation;
        node().m_transform.setDirty();
    }
};

node.addComponent(TScriptComponent::make<SpinScript>());
```

Hooks, in order: `onAttach` whenever the component joins a live scene (a reparent detaches and
attaches again); `onStart` once per script lifetime, at the start of the next simulated frame
after the first attach and before the script's first phase call (other scripts'
`onAttach` has run by then, so look siblings up there rather than relying on attach order); then
`earlyUpdate` / `update` / `lateUpdate` each frame, `fixedUpdate` once per physics step, and
`onEvent` for layer events (mark one handled to stop later scripts seeing it). `scene()` and
`node()` reach the owners. While the editor pauses the simulation nothing runs, starts included.
A script destroyed mid-phase is skipped for the rest of it; one added mid-phase starts next frame.

Prefer scripts for camera controllers, spawners, door logic, etc. Prefer new **systems** when many entities need the same bulk behaviour.

### Physics (fixed timestep)

`TPhysicsSystem` uses a Gaffer-style accumulator: render/`dt` stays variable; only physics steps at `1/60` (max 8 substeps, frame clamp 0.25s). After stepping it writes an **interpolated** pose (`mix` translation + `slerp` orientation by leftover alpha) so motion stays smooth when the display rate ≠ 60. Order each frame: **scripts → physics → animation ->** `computeTransforms`. Physics reads poses with `worldMatrix()` (see [Transforms](#transforms--locals-cached-globals-worldmatrix) above) because it runs before the cache is filled. Each fixed step runs **`TSystem::fixedUpdate` on every system (scripts included) → springs → integrate (linear + angular) → collide/resolve**: `TPhysicsSystem` drives the fixed step, so a scene without it gets no `fixedUpdate`.

<a id="forces-per-frame"></a>**Forces are per frame.** Forces added before the physics update
(scripts' `update`, …) act on every fixed step of that frame, then expire, also when the frame ran
no step. A steady `addForce` each frame therefore gives the same motion at any frame rate. Forces
added in `fixedUpdate` count for that step only. A one-off push from `update` can be dropped on a
frame that runs no step, so put impulses on the velocity (`m_linearVelocity`) or add them in
`fixedUpdate`.

**Broadphase** rebuilds a uniform spatial hash each fixed step (`TPhysicsSystem::m_broadphaseCellSize`, default 2 world units). Candidate pairs share a cell, then AABB + narrowphase run as before.

**Layers / masks** (Godot / Bullet style) live on `TColliderComponent`:

- `m_layer` — bit flags for what this collider *is*
- `m_mask` — bit flags for what it collides *with*
- Pair is tested only when both agree: `(A.layer & B.mask) != 0 && (B.layer & A.mask) != 0`
- Defaults: `layer = TPhysicsLayer::g_default`, `mask = TPhysicsLayer::g_all` (everything still collides)
- The engine defines only `g_default` (bit 0) and `g_all`. Games define their bits with
  `TPhysicsLayer::bit( n )` and name them once at startup, `TPhysicsLayerNames::get().setName( g_player, "Player" )`
  (the layer's single bit), so the inspector shows a checkbox per named layer

Scripts already receive the same variable app `dt` as the rest of the frame
(`TApplication` / `TTime` → `TSceneLayer` → `TScriptSystem`). Prefer that for
gameplay / camera motion. Physics advances with the bound `TTime::fixedDt()`
(default `TTime::g_kDefaultFixedDt` = 1/60), bound through `TSystem::bind`
(`TSystemContext::m_time`) so physics does not include `TApplication`. Do not drive dynamic bodies with variable `dt`. Change the step
with `time().setFixedDt(...)`.

```cpp
#include "Tomos/systems/physics/TPhysicsLayers.hh"

constexpr uint32_t g_dynamic = TPhysicsLayer::bit( 2 );  // game-defined bits
constexpr uint32_t g_static  = TPhysicsLayer::bit( 1 );
constexpr uint32_t g_zone    = TPhysicsLayer::bit( 4 );

auto& body = node.emplaceComponent<TRigidBodyComponent>();
body.setMass(1.0f);

auto& col = node.emplaceComponent<TColliderComponent>();
col.m_shape = TColliderShape::Sphere; // or Box / Capsule / Cylinder
col.m_radius = 0.5f;                  // Sphere: x max|scale|; Capsule/Cylinder: x max(|sx|,|sz|)
col.m_layer = g_dynamic;
col.m_mask  = g_static | g_dynamic | g_zone;

// Unit box (±0.5): leave halfExtents at 0.5 and size with Transform scale.
// col.m_halfExtents = { 0.5f, 0.5f, 0.5f };
// node.m_transform.setScale({ 4.0f, 0.3f, 4.0f });

// Capsule / Cylinder along local +Y (shaft half-length; capsule also has hemispheres of m_radius):
// col.m_shape = TColliderShape::Capsule; // or Cylinder
// col.m_radius = 0.5f;
// col.m_halfHeight = 0.5f;              // × |sy|

// Forces / torques from scripts (update: every step this frame; fixedUpdate: that step; see "Forces are per frame"):
body.addForce({ 0, 10, 0 });
body.addTorque({ 0, 2, 0 });
body.addForceAtPoint({ 0, 10, 0 }, worldPoint, /*com=*/node.worldMatrix()[3]);
// Snap sim pose (don't write dynamic transform directly — it is interpolated):
body.teleportTo({ 0, 4, 0 });
// body.teleportTo({ 0, 4, 0 }, glm::quat{1,0,0,0});

// Distance spring (owner = endpoint A; other node or world anchor = B):
auto& spring = node.emplaceComponent<TSpringComponent>();
spring.m_other = other.handle();          // or spring.m_useWorldAnchor = true; spring.m_worldAnchor = {…};
spring.m_restLength = -1.0f;              // capture on first fixed step
spring.m_stiffness = 100.0f;
spring.m_damping = 5.0f;
// Optional attachment offsets (torque via force-at-point):
// spring.m_localOffsetA = { 0.5f, 0, 0 };

// Trigger zone (no resolve; enter / stay / exit via callback):
auto& zoneCol = zone.emplaceComponent<TColliderComponent>();
zoneCol.m_shape = TColliderShape::Box;
zoneCol.m_isTrigger = true;
zoneCol.m_layer = g_zone;
zoneCol.m_mask  = g_dynamic; // only sense dynamic bodies
zoneCol.m_onCollision = [](const TCollisionEvent& e) {
    if (e.m_phase == TCollisionPhase::Enter) { /* pickup / door / etc. */ (void)e.m_other; }
};

// Solid contacts report too when either collider opts in (normal from other toward self):
col.m_reportContacts = true;
col.m_onCollision = [](const TCollisionEvent& e) { if (!e.m_trigger && e.m_phase == TCollisionPhase::Enter) { /* landed, hit, … */ } };

// Every reported pair, scene-wide (adding or removing inside a callback is fine):
auto& physics = scene().ecs().getSystem<TPhysicsSystem>();
const TCollisionListenerId listener = physics.addCollisionListener([](const TCollisionEvent& e) { (void)e; });
physics.removeCollisionListener(listener);
```

**Queries.** `raycast( ray, maxDist, mask, ignore )` returns the nearest hit (node, collider, point,
normal, distance) among colliders whose layer is in `mask`; triggers count (mask them out), and a
collider the ray starts inside is not hit. Statics are found through the cached grid (a 3D DDA
along the ray, clipped to the grid's bounds, so an unbounded ray is fine), movers by an AABB test
each (the mover list is cached), at their simulated pose. `overlapSphere( center, radius, mask )` returns the overlapping
colliders as a span into a buffer the next `overlapSphere` reuses. Both see static colliders as of
the last physics update. With the camera: `TCameraSystem::screenRay( mousePixel, viewportSize )`
gives the ray.

```cpp
if (auto ray = scene().ecs().getSystem<TCameraSystem>().screenRay(mouse, viewport))
    if (auto hit = physics.raycast(*ray, 500.0f, g_static))
        TLOG_INFO() << "clicked " << hit->m_node->m_name << " at " << hit->m_distance;
```

Dynamics use **linear + angular** state (Gaffer 3D): quaternion orientation, body-space inertia diagonal from sphere/box/capsule/cylinder collider, `addForceAtPoint` / `addTorque`, and contact impulses that use point velocity `v + ω × r`. Render interpolation `slerp`s orientation. Contacts remain **impulse-based** (not spring collision). **Springs** (`TSpringComponent`) apply Hooke + damper forces each fixed substep before integrate — node↔node or world anchor, with optional local attachment offsets. **Trigger** colliders (and contacts of colliders with `m_reportContacts`) report enter / stay / exit through `TColliderComponent::m_onCollision` and the `TPhysicsSystem` collision listeners. The shape maths (narrowphase and ray casts) lives in `systems/physics/TPhysicsShapes`. Box–box uses SAT; capsule/cylinder use segment + radius (and flat caps for cylinder). Collider sizes are **local × node scale**. Contact bounce uses `m_restitution` only when inbound normal speed ≥ `TPhysicsSystem::g_kRestNormalSpeed` (0.5). Best with root-level nodes.

---



## How to add a new component + system

Use this when a feature is “many entities, same update rule” (physics body, AI, audio emitter…).

1. **Component** under `src/Tomos/systems/<area>/` (or in your game):

```cpp
class TOMOS_ANN( Reflect::ComponentMeta{ "foo", "Foo" } ) TFooComponent : public TComponent {
public:
    float m_strength = 1.0f;
};
```

2. **System** as `TTypedSystem<TFooComponent>`. Every hook is optional:

```cpp
class TFooSystem : public TTypedSystem<TFooComponent> {
public:
    void bind( const TSystemContext& p_ctx ) override { m_scene = p_ctx.m_scene; }  // scene, gpu, assets, time, ecs, audio
    void componentCreated( TSceneNode& p_node, TComponent& p_component ) override { /* track */ }
    void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override { /* untrack */ }

    void update( float p_dt ) override { /* per frame; also earlyUpdate / lateUpdate */ }
    void fixedUpdate( float p_dt ) override { /* per physics step, before integration */ }
    void onEvent( TEvent& p_event ) override { /* layer events while simulating */ }

    // Only if the GPU needs it: runs in onRender after computeTransforms, in system order. The
    // frame state is cleared once before the first system: append (push_back), never clear.
    void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override { /* e.g. p_state.m_lights.push_back( ... ) */ }

    // Phases that keep running while the editor pauses the simulation (default: none).
    [[nodiscard]] TSystemPhaseMask pausedPhases() const override { return phaseMask( TSystemPhase::Late ); }
};
```

3. **Register** it with an order (`systems/TSystemOrder.hh`): every phase, populate included,
   runs systems in ascending order, and equal orders keep insertion order. The built-ins sit at
   `g_script` 100, `g_game` 150 (the default), `g_physics` 200, … `g_camera` 500 (before mesh, whose
   populate culls against the camera), … `g_audio` 1200. A `populate` that reads this frame's camera
   matrices (culling, billboards, distance sorting) needs an order after `g_camera`. A scene adds
   its systems in `registerSystems`, which runs once per scene, before the defaults; registering a
   subclass of a built-in there replaces it, because a default is only added when no system of that
   type (or derived) exists.

```cpp
class MyScene : public TScene {
    // After the camera: TFooSystem::populate culls against this frame's view.
    void registerSystems( TECS& p_ecs ) override { p_ecs.addSystem( std::make_unique<TFooSystem>(), TSystemOrder::g_camera + 50 ); }
};
```

   A system added later (after the scene was bound) is bound at once and, if the scene is
   active, gets `componentCreated` for every matching component already attached. One added
   from a `componentCreated`, an `addChild` subtree or another system's `bind` joins once that
   finishes, so each component still reaches it exactly once.
4. Attach on nodes: `node.emplaceComponent<TFooComponent>();` and register the type for save /
   load and the inspector: `TComponentRegistry::get().registerType( Reflect::makePodComponent<TFooComponent>() )`.

A component no system handles is fine (plain data); Debug builds note it once per type.

---



## How to work with materials

Materials live in [TVkMaterial.hh](../src/Tomos/gpu/vulkan/TVkMaterial.hh).

### What a material is today

- One **MaterialUBO** (base color, emission, metal, rough, normal scale, alpha cutoff, ignoreAlpha, hasNormalMap).
- Four **textures** on descriptor set 1 (`layouts().m_material`):
  - binding 1 base color  
  - binding 2 metallic-roughness  
  - binding 3 emission  
  - binding 4 normal
- A **mesh technique** (`TMeshTechniqueId`) — which shader/pipeline the material uses
(`Forward` is built in; games register their own, see [Recipe D](#recipe-d--new-mesh-technique-material-owns-a-shader)).
Pipelines live on the renderer; the material stores only the id.
- An optional **storage buffer** at set 1 binding 5, filled from `TVkMaterialDesc::m_storageData`
(bytes copied once into a host-visible SSBO, partially bound so most materials leave it empty).
Its layout is defined by the technique.

Mesh techniques also see the **bindless texture table** (`TVkTextureTable`, the one sprites use)
at set 2; get a slot with `renderer->textureSlot( image )`.

The forward shader samples **base + metallic-roughness**, **emission texture × emission factor**, and **normal maps** when `hasNormalMap` is set (TBN from mesh tangents). Meshes without Assimp tangents get a flat `(1,0,0,1)` fallback stream so pipelines can always bind tangents.

**Texture sentinels** on `TVkGpu`:

- `defaultTexture()` — 1×1 white for intentional “no map” slots (optional MR/emission/normal, untinted sprites).
- `missingTexture()` — black/magenta checkerboard when a referenced file fails to load (glTF textures, `TSceneResourceBag::loadImage`).



### Alpha


| glTF mode | Engine behaviour                                                                                                                                                                         |
| --------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Opaque    | Drawn solid (`ignoreAlpha = 1`), depth write on                                                                                                                                          |
| Mask      | Discard below cutoff (`ignoreAlpha = 0`), depth write on                                                                                                                                 |
| Blend     | Sorted back-to-front, alpha-blended (`ignoreAlpha = 1` — skip discard; base.a drives framebuffer blend), depth test **without** write (no OIT — overlapping translucency is approximate) |




### Creating a material in code (no glTF)

```cpp
TVkMaterialDesc desc{};
desc.m_baseColorFactor = { 1, 0.2f, 0.1f, 1 };
desc.m_metallicFactor  = 0.0f;
desc.m_roughnessFactor = 0.6f;
desc.m_technique       = TMeshTechniqueId::Forward; // or a registered technique (+ m_storageData)
desc.m_baseTexture     = &gpu->defaultTexture(); // or your uploaded TVkImage
// …
auto mat = std::make_unique<TVkMaterial>(
    gpu->device(), gpu->physDevice(), gpu->descPool(),
    gpu->layouts().m_material, desc);
```

(`m_material` is the live 4-texture material layout. Keep materials / meshes /
textures owned by a `TGpuAsset` or your own long-lived store — draw calls only
store **pointers**.)

### Changing material parameters at runtime

Use the setters on `TVkMaterial` (`setBaseColorFactor`, `setMetallicFactor`,
`setRoughnessFactor`, `setEmissionFactor`, `setNormalScale`, `setAlphaCutoff`).
Each flushes the UBO via `push()`.

---



## How to add shader effects

Shaders live in:

`src/Tomos/gpu/vulkan/shaders/`

CMake compiles them with `glslc` via `tomos_compile_shaders(TomosShaders …)` into
`<build>/_tomos/shaders/*.spv`. `tomos_deploy_runtime` copies them next to the
app binary (same helper games use). Release / RelWithDebInfo also pass
`glslc -O`. Fallback path macro: `TOMOS_SHADER_DIR` (used when not launched from
the binary directory). Game-owned GLSL: `tomos_compile_shaders(MyShaders SOURCES …)` then
pass `SHADERS MyShaders` to `tomos_deploy_runtime`. Configure **fails** if a game basename
collides with an engine shader (flat `shaders/<name>.spv`).

### Current shader map


| File                                                                            | Stage    | Role                                                   |
| ------------------------------------------------------------------------------- | -------- | ------------------------------------------------------ |
| `shadow.vert`                                                                   | Vertex   | Depth-only shadow map (static)                         |
| `skinned_shadow.vert`                                                           | Vertex   | Depth-only shadow map (skinned)                        |
| `cluster_cull.comp`                                                             | Compute  | Assign lights to 16×9×24 clusters                      |
| `forward.vert`                                                                  | Vertex   | World pos / normal / UV / view depth                   |
| `skinned.vert`                                                                  | Vertex   | 4-influence GPU skinning → world pos/normal            |
| `forward.frag`                                                                  | Fragment | Cluster lookup + GGX + PCF shadows                     |
| `common/lighting.glsl` / `common/mesh_vert.glsl` / `common/mesh_shading.glsl` | Includes | Clustered GGX + shadows (`shadeSurface`; lit sprites use `shadeReceived`), mesh vertex transform, material bindings |
| `common/color.glsl`                                                             | Include  | `srgbToLinear` / `linearToSrgb` (canvas colors, tonemap grade) |
| `sprite.vert`                                                                   | Vertex   | Vertex-pulled billboard quads from the sprite SSBO     |
| `sprite.frag`                                                                   | Fragment | Texture × tint, `shadeReceived` when lit; cutout / blend |
| `particle_sim.comp`                                                             | Compute  | Update / emit / free-list GPU particle pool            |
| `particle.vert`                                                                 | Vertex   | Vertex-pulled spherical billboards from particle pool  |
| `particle.frag`                                                                 | Fragment | Soft disc × tint, additive blend                       |
| `fullscreen.vert`                                                               | Vertex   | Full-screen triangle for all post passes               |
| `fog.frag`                                                                      | Fragment | Exponential distance fog                               |
| `bloom_extract.frag` / `bloom_downsample.frag` / `bloom_upsample.frag` / `bloom_composite.frag` | Fragment | Threshold → Dual Kawase → add |
| `tonemap.frag`                                                                  | Fragment | Neutral curve + grade → swapchain                      |




### Descriptor contracts (must stay in sync with C++)

**Forward graphics — set 0** (owned by `TVkClusteredRenderer`):


| Binding | Type                 | Contents                |
| ------- | -------------------- | ----------------------- |
| 0       | UBO                  | `TSceneUBO`             |
| 1       | SSBO                 | instances               |
| 2       | SSBO                 | lights                  |
| 3       | SSBO                 | light grid cells        |
| 4       | SSBO                 | light index list        |
| 5       | sampler2DArrayShadow | shadow maps             |
| 6       | SSBO                 | bone palette (`mat4[]`) |
| 7       | SSBO                 | sprites (`TSpriteData[]`) |


**Forward graphics — set 1** (per material, `layouts().m_material`):


| Binding | Type                                  |
| ------- | ------------------------------------- |
| 0       | Material UBO                          |
| 1–4     | textures (base, MR, emission, normal) |


**Sprite graphics** use the forward pipeline layout: sprites come from set 0 binding 7 and
textures from the bindless table (set 2) via `TSpriteData::m_textureIndex`. The cutout and blend
pipelines differ only in the `sprite.frag` specialization constants `kAlphaToCoverage` / `kBlend`.

**Cluster compute — set 0:** scene UBO, lights, grid, indices, atomic counter.

**Particle sim — set 0:** sim UBO, particle pool, free list, counters, flat draw
list, emitters, then the per-texture bucketing trio: `TParticleTexBuckets`
(binding 6), the compacted draw-index list (7) and one `VkDrawIndirectCommand`
per texture slot (8).

**Particle draw — set 0:** scene UBO, particle pool, compacted draw indices,
`TParticleTexBuckets` (the vertex shader adds `offsets[texIndex]` to
`gl_InstanceIndex`). Set 1 = the batch texture (`m_spriteTexLayout`).

Layouts live in `TVkClusteredRenderer::createLayouts`.

If you change a layout in GLSL, update `TVkClusteredRenderer::createLayouts` / `createFrameResources` and the matching `struct` in `TVkPass.hh`.

### Recipe A — tweak the look (same pipeline)

1. Edit `forward.frag` (e.g. ambient, BRDF) or a post shader (`tonemap.frag`, `fog.frag`, …).
2. Rebuild (`TomosShaders` / the app target) and relaunch the app. SPIR-V is compiled at
  configure/build time via `glslc`; there is no runtime shader hot-reload.



### Recipe B — new material feature (extra uniform / texture)

1. Extend `TMaterialUBO` / `TVkMaterialDesc` / material constructor writes.
2. If you need a new sampler, extend `TVkLayouts::m_material` in `TVkGpu::createLayouts` and the material descriptor writes.
3. Mirror fields in `forward.frag`.
4. Optionally teach `TGltfLoader` to fill the new fields from Assimp.



### Recipe C — entirely new pass / technique (e.g. outline, decals)

Draws that fit inside the forward pass (decals, outlines, debug geometry) do not need an engine
change: use a [render hook](#recipe-e--render-hooks-draw-inside-the-forward-pass). For a pass of
its own:

1. Add GLSL under `shaders/`, list it in the engine `tomos_compile_shaders(TomosShaders …)` `SOURCES` (root `CMakeLists.txt`).
2. Create pipeline(s) in `TVkClusteredRenderer::createPipelines`.
3. Record commands in a new `recordXPass` and call it from `render()` in the right barrier order.
4. Leave the swapchain in `COLOR_ATTACHMENT_OPTIMAL` if later overlays still need to draw.

Do **not** put pass logic back into `TVkGpu` — keep `TVkGpu` as device/swapchain/frame plumbing.

### Recipe D — new mesh technique (material owns a shader)

Materials select a `TMeshTechniqueId`; the renderer keeps one set of PSOs per technique
(opaque / blend, each optionally skinned). `drawMesh` does `m_meshTechniques[material->technique()].pick(blend, skinned)`
— no growing switch. Unsupported slots are `VK_NULL_HANDLE` and that draw is skipped.

1. Write the GLSL in your game and compile it with `tomos_compile_shaders(MyShaders SOURCES …)`
   (`SHADERS MyShaders` in `tomos_deploy_runtime`). Engine includes such as
   `common/mesh_vert.glsl` / `common/mesh_shading.glsl` resolve; basenames must not clash with engine
   shaders (prefix them, e.g. `mygame_terrain.frag`).
2. Register it once after `initGpu()`, outside a frame (pipelines are built right away and rebuilt
   with the renderer's other pipelines):

```cpp
const TMeshTechniqueId terrain = gpu()->renderer()->registerMeshTechnique(
        { .m_name = "mygame_terrain", .m_vertSpv = "mygame_terrain.vert.spv", .m_fragSpv = "mygame_terrain.frag.spv",
          .m_skinnedVertSpv = {} /* empty: no skinned variant */, .m_opaque = true, .m_blend = false } );
// Registering the same name again returns the same id; findMeshTechnique( "mygame_terrain" ) looks it up.
```

3. Set `TVkMaterialDesc::m_technique = terrain` (and usually `m_alphaMode`, `m_storageData`).

The contract every technique shares (the forward pipeline layout):

| Set | Binding | Contents |
|-----|---------|----------|
| 0 | 0–7 | Scene: `TSceneUBO`, instances, lights, light grid, light indices, shadow maps, bones, sprites ([set 0 table](#descriptor-contracts-must-stay-in-sync-with-c)) |
| 1 | 0–4 | Material UBO and its four textures |
| 1 | 5 | Optional read-only storage buffer from `TVkMaterialDesc::m_storageData`; its layout is the technique's |
| 2 | 0 | Bindless texture table (`renderer->textureSlot( image )`) |

Vertex streams are the mesh's position / UV / normal / tangent (plus joints / weights for skinned
variants), the render target is the HDR + depth forward pass with the scene's MSAA, and cull mode
is dynamic. Noc-In-Dan's ground (`shaders/nocindan_ground.*`) is a worked example: a per-cell id
grid and a layer table in the storage buffer, layer textures from the bindless table.

`TSceneUBO::m_time` / `scene.time` is filled each frame from `TTime::elapsed()`
for animated techniques.

### Recipe E — render hooks (draw inside the forward pass)

A `TRenderHook` records custom draws into the forward pass, at `TRenderStage::AfterOpaque` (opaque
meshes and cutout sprites are down, depth is written) or `AfterTransparent` (just before the pass
ends):

```cpp
class DecalHook : public TRenderHook {
public:
    void onTargetsChanged( const TRenderTargetInfo& p_info, bool p_pipelinesChanged ) override
    {
        if ( p_pipelinesChanged ) { /* (re)build pipelines: formats, samples, forward layout */ }
        // else only p_info.m_extent changed
    }
    void record( VkCommandBuffer p_cmd, const TRenderHookCtx& p_ctx ) override { /* bind your pipeline + sets, draw */ }
    void destroy() override { /* release Vulkan objects */ }
};

DecalHook& hook = gpu()->renderer()->addRenderHook( TRenderStage::AfterOpaque, std::make_unique<DecalHook>() );
// ... later, outside an open frame:
gpu()->renderer()->removeRenderHook( hook );
```

- `onTargetsChanged` runs on add and whenever the forward targets change. `p_pipelinesChanged` is
  true on add and when the formats, sample count or layouts did (MSAA change), false when only the
  extent did (resize): rebuild pipelines only on true. `TRenderTargetInfo` has the color / depth
  formats (`g_kHdrFormat` / `g_kDepthFormat`), sample count, extent, the forward pipeline layout and
  the scene set layout.
- `record` gets the frame index, the `TFrameState`, the scene descriptor set (set 0 of the forward
  layout) and the extent. Viewport and scissor are already set; leave them. The renderer rebinds its
  own state afterwards.
- `addRenderHook` returns the hook as its own type. The renderer owns it until `removeRenderHook`
  (outside an open frame: it waits for the device, then calls `destroy`) or its own end (`destroy`
  too). A hook takes its per-frame data from the game system that owns it, written in that system's
  `populate`; `TFrameState` does not grow.

---



## How to add / change lights and shadows



### Lights

`TLightComponent` fields drive `TLightSystem::populate` → `TLightData` → shaders.


| Type        | `m_type` in GPU | Shadow support                                                                 |
| ----------- | --------------- | ------------------------------------------------------------------------------ |
| Point       | 0               | Yes — 6 consecutive array layers (cubemap faces), far = `m_maxRange`           |
| Directional | 1               | Yes — 4 CSM cascades (stable bounding spheres + texel snap), consecutive layers |
| Spot        | 2               | Yes — perspective VP from outer cone, one array layer                          |


Limits (constants in `TRenderLimits.hh`, re-exported via `TVkPass.hh`): 128 lights,
16 shadow-map layers @ 2048² (`g_kMaxShadowMaps`), 64 lights per cluster. Point
casters consume **6 layers** each (`g_kPointShadowFaces` in `TPointShadow.hh`).
Directional casters consume **4 layers** (`g_kDirShadowCascades` in `TDirShadow.hh`).

### To add a new light behaviour

1. Pack extra fields in `TLightData` (keep `alignas(16)` / std430 matching the GLSL `Light` struct).
2. Fill them in `TLightSystem::populate`.
3. Update `shadeLight` in `common/lighting.glsl` and the sphere/AABB test in `cluster_cull.comp`.



### Shadow knobs

- Directional CSM (`TDirShadow.hh`): `g_kDirShadowCascades`, `g_kDirShadowMaxDistance` (280),
  `g_kDirShadowSplitLambda`, `g_kDirShadowFadeFraction`, `g_kDirShadowCasterReach`. A cascade is the bounding sphere of its frustum slice (radius
  depends only on the projection), snapped to texels in an origin-anchored light view, so
  shadows do not shimmer as the camera moves. The sun node position is ignored.
- Layers: a shadowed light owns `m_shadowLayerCount` consecutive layers from `m_shadowLayer`,
  each with its own `TLightData::m_shadowVP[i]` (point 6 faces, directional 4 cascades, spot 1).
  The shadow pass and `sampleShadowLayer` treat every layer the same, so a new shadow type only
  needs its matrices in `TLightSystem`.
- PCF / cascade blend / bias: `common/shadow.glsl`. 3×3 bilinear PCF, `k_cascadeBlend` cross-fades
  cascades. Receivers move `k_shadowNormalOffset` texels along the normal and
  `k_shadowLightOffset` toward the light (texel size in world units from `m_shadowTexelSlope`).
  Every lit shader gets it through `shadeSurface` in `common/lighting.glsl`.
- Point cubemap: `g_kPointShadowNear`, `g_kPointShadowEdgeTexels` and `g_kPointShadowTanHalf` in
  `TPointShadow.hh`. Faces are padded past 90° so PCF taps stay inside their face; the shader
  picks the face with `pointShadowFace` (same order as `pointShadowFaceVP`). Far plane is the
  light’s `m_maxRange`.
- Raster depth bias: shadow pipeline state in `TVkClusteredRenderer::createGraphicsPipelines`.
- Resolution / layer count: `g_kShadowMapSize` / `g_kMaxShadowMaps`.

Only meshes cast shadows: `TMeshComponent::m_castShadow` (default true).
Ambient comes only from lights of type `TLightType::Ambient`: `TLightSystem` sums their
`color × intensity` into `TFrameState::m_ambient` → `SceneUBO.ambient` (they never enter the
light list, clusters or shadows). No ambient light → no fill.

**Lit sprites.** Sprites are unlit by default (texture × tint). With `TSpriteComponent::m_lit`
(or `TSpriteRigComponent::m_lit`) they go through `shadeReceived`: texture × (ambient + each
clustered light × attenuation × shadow), with no angle term so the painted shading is kept.
Directional lights are weighted by their elevation, as the ground under the sprite receives them;
point and spot lights count fully. Sprites never cast shadows.

**Shader includes.** `common/lighting.glsl` holds the scene UBO, light buffers, shadows, BRDF,
`lightIncidence`, `shadeLight`, `shadeSurface`, `shadeReceived`, `clusterAt` and `applyDebugView`;
`common/mesh_shading.glsl` adds the material bindings and a `shadeSurface` overload that reads the
mesh varyings.

**Tonemap / grade / vignette.** `TPostTonemap` (always last) applies exposure → neutral curve
(identity up to 0.8, soft shoulder above) → lift/gamma/gain, contrast, saturation and tint (sRGB
space) → vignette. Fields are
public and editable in the renderer debug panel; defaults are neutral (vignette off).

### Debug views (cluster visualization)

Set `TFrameState::m_debugMode` (`TDebugView` in `TVkPass.hh`) — the editor
debug Renderer panel has a combo for it:


| Mode           | Shows                                                                                               |
| -------------- | --------------------------------------------------------------------------------------------------- |
| `ClusterGrid`  | One hashed color per froxel — the actual cluster frustums (16×9 screen tiles × 24 log-depth slices) |
| `LightHeatmap` | Lights-per-cluster load, blue (0) → red (`g_kMaxLightsPerCluster`)                                   |
| `DepthSlices`  | Only the logarithmic Z subdivision                                                                  |


Rendered by `forward.frag` (blended 65 % over the lit HDR result), driven by the
`m_debug` field at the end of `TSceneUBO`.

Mesh **CPU frustum culling** is separate — see [Frustum culling](#frustum-culling).

---



## How to add post effects (bloom, fog, …)

The scene no longer writes the swapchain directly.  Flow:

```
shadows → cluster cull → forward (opaque → cutout sprites → blend meshes → blend sprites)
        → particle sim+draw → HDR + depth
        → TPostStack (fog → bloom → tonemap → swapchain)
        → UI overlays
```

Forward writes **HDR** `R16G16B16A16_SFLOAT` (per-FIF ping-pong `m_hdrA[i]` /
`m_hdrB[i]`) and **depth** `D32_SFLOAT` (also per FIF). Bloom mips, the shadow
atlas, particle SSBOs, and editor `sceneColor` are likewise per
`g_kFramesInFlight` so overlapping frames do not rewrite a sibling's targets.
Tonemap is the only effect that writes the swapchain; the image stays in
`COLOR_ATTACHMENT_OPTIMAL` so UI overlays can `LOAD` over it.

Effects live under `gpu/vulkan/post/`:


| Class          | Default | Tunables                                                                              | Role                                              |
| -------------- | ------- | ------------------------------------------------------------------------------------- | ------------------------------------------------- |
| `TPostFog`     | off     | `m_density`, `m_color`                                                                | Distance fog                                      |
| `TPostBloom`   | on      | `m_threshold`, `m_strength`, `m_iterations`                                           | Threshold → Dual Kawase pyramid → add             |
| `TPostTonemap` | always  | —                                                                                     | Neutral curve + grade → swapchain (cannot disable) |


Toggle / tune from the Renderer panel, or in code:

```cpp
auto* bloom = gpu->renderer()->postStack().find<TPostBloom>();
bloom->m_enabled = false;
```

**Adding a new effect:** implement `TPostEffect` (`onResize` / `record` / `destroy`, plus
`releaseTargets` for size-dependent images) and add it, from the engine or from game code at any
time after `initGpu()`:

```cpp
auto& post = gpu()->renderer()->postStack();
post.add( std::make_unique<GrayscaleEffect>() );              // before the tonemap, which stays last
post.addBefore<TPostBloom>( std::make_unique<HeatHaze>() );   // before the first effect of a type
```

An effect added after the stack was sized gets `onResize` with the last context at once, and again
on every resize. Read/write HDR via `ctx.m_hdr` / `ctx.m_hdrOther` then `ctx.swapHdr()`. Use
**per-frame descriptor sets** (`ctx.m_frameIndex`, `g_kFramesInFlight`) — never update a set already
recorded into an in-flight command buffer. Game shaders go through `tomos_compile_shaders` like
mesh techniques.

This is an ordered effect stack, not a full render graph yet (barriers are still
hand-written inside each effect).

---



## Frustum culling

`TMeshSystem::populate` extracts the camera frustum from `m_viewProj` and skips
meshes whose **world AABB** is fully outside.  Local AABBs are computed at glTF
load time (`TVkMesh::m_aabb`).  Debug UI shows `meshes total / frustum-culled`.

Shadow casters are *not* dropped entirely: a culled mesh with `m_castShadow`
stays in the draw list with `TDrawCall::m_visible = false`, so the forward pass
skips it but the shadow passes still render it (off-screen geometry must keep
casting shadows into the visible scene).

Skinned meshes still use the bind-pose AABB (imperfect if the pose exceeds it).
Plane extraction lives in `util/math/TFrustum.hh` and follows the Vulkan
0-to-1 depth convention.

---



## How to render world sprites / billboards

Sprites in the 3D scene are just another component — no renderer code needed:

```cpp
TSceneNode& node = scene().createNode("Marker");
node.m_transform.m_translation = { 0.0f, 3.0f, 0.0f };
node.m_transform.setDirty();

auto& sprite    = node.emplaceComponent<TSpriteComponent>(myTexture);  // TVkImage*, or nullptr = white
sprite.m_size   = { 0.5f, 0.5f };                 // world units
sprite.m_color  = { 1.0f, 0.8f, 0.2f, 0.9f };     // tint * alpha
sprite.m_mode   = TBillboardMode::Spherical;      // or Cylindrical / Fixed
sprite.m_uvMin  = { 0.0f, 0.0f };                 // atlas sub-rect
sprite.m_uvMax  = { 0.5f, 0.5f };
scene().addChild( &node );
```

**Flipbook.** A sprite sheet animates without a script: `m_flipbook` splits the `m_uvMin..m_uvMax`
region into `m_columns × m_rows` frames and plays `m_frameCount` of them at `m_fps`, row by row from
the top left (`m_loop`, else it holds the last frame; `m_phase` offsets the clock to desync
copies). The frame comes from the frame clock in populate, so the component is never written and
pausing freezes it.

```cpp
sprite.m_flipbook = { .m_columns = 6, .m_frameCount = 6, .m_fps = 9.0f };  // a 6-frame strip
```

Billboard modes:


| Mode          | Behaviour                       | Use for                         |
| ------------- | ------------------------------- | ------------------------------- |
| `Spherical`   | Always faces the camera         | Particles, glows, light gizmos  |
| `Cylindrical` | Rotates around world Y only     | Trees, characters, signs        |
| `Fixed`       | World XY plane, no billboarding | Decals-on-a-plane, flat markers |


Alpha modes (`TSpriteAlphaMode`, the sprite analogue of material `TMatAlpha`):

| Mode                 | Depth                                            | Draw order                                              | Use for                                   |
| -------------------- | ------------------------------------------------ | ------------------------------------------------------- | ----------------------------------------- |
| `Cutout` (default)   | Test + **write** for texels >= `m_alphaCutoff`    | With opaque meshes, before blend meshes                 | GIF/video boards, hard-edged icons, foliage |
| `Blend`              | Test only, no write                              | Back-to-front after blend meshes, before particles      | Glows, fades, anything with tint alpha < 1 |

Sprites draw in the same forward HDR/depth pass as meshes.
Cutout writes depth so later blend/particles can occlude correctly. With MSAA
(typically 4x), the cutout pipeline enables **alpha-to-coverage** and the
fragment shader outputs screen-space coverage around `m_alphaCutoff` so
billboard edges anti-alias under camera motion. Blend sprites never write
depth. Particles (additive) draw after the whole forward pass. Fog/bloom/tonemap
still see sprite depth/color.

How it flows through the frame:

1. `TSpriteSystem::populate` collects sprites in the camera frustum into `TFrameState::m_sprites` /
  `m_spriteBatches`: cutout sprites first (depth handles order), then blend sprites
   **back-to-front**. Consecutive sprites of the same mode become one instanced draw; textures
   are bindless, so they never split a batch.
2. `TVkGpu::startFrame` uploads them into the per-frame sprite SSBO (`g_kMaxSprites = 32 768`).
3. `recordForwardPass` draws cutout batches after opaque/mask meshes, then blend
   batches after sorted blend meshes. `sprite.vert` expands each instance into a
   quad (vertex pulling — no vertex buffers); `sprite.frag` samples texture × tint, shades it
   when lit, discards blend texels below 1/255 and outputs coverage alpha for MSAA A2C on cutout.

Sprites are unlit unless `m_lit` is set (see **Lit sprites**) and never cast shadows.

> Limitations (no OIT): blend meshes and blend sprites are two separately sorted
> groups (painter's order between them); overlapping translucent sprites are
> approximate; particles are additive, drawn last, and not depth-sorted against
> blend content. Prefer cutout when you can.

For a texture, upload a `TVkImage` (same path as material textures) and keep it
alive — the component only borrows the pointer.

### Animated textures (GIF / WebP / video)

`TSceneResourceBag::resolveTexture` routes by extension:


| Extension                           | Path                                                     |
| ----------------------------------- | -------------------------------------------------------- |
| `.png` `.jpg` `.jpeg` `.bmp` `.tga` | Static via stb (`loadImage`)                             |
| `.gif` `.webp`                      | Cached frame decode (FFmpeg) → shared CPU cache          |
| `.mp4` `.webm` `.mov` `.mkv` `.avi` | Streaming video decode (one FFmpeg decoder per instance) |


With `p_shared=true` (default), `resolveTexture` keeps **one playback instance per
path** — later resolves of the same GIF share that clock and do not overwrite
playing/speed/looping. Pass `p_shared=false` for an independent instance. Each
instance owns a stable `TVkImage` (mipLevels = 1). Systems call
`TSceneResourceBag::markTextureUsed( image )` from populate for what they draw (sprites once per
bindless slot, particles once per texture slot, meshes per visible override; game systems do
the same), and `TAnimatedTextureSystem` advances only the marked animations, re-uploading via
`TVkGpu::updateImage` — shaders and descriptor sets stay unchanged. Marks from populate on frame N
are consumed by the tick on frame N+1, so a newly drawn animation starts one frame late, and one
that is culled or not drawn pauses (and costs no decoding). Those per-frame uploads go through
the async upload ring (below), so decoding a new video frame no longer stalls
rendering. Same-path `bindTexture` early-out still applies opts (inspector edits).

```cpp
TBagAnimatedTextureRef opts{ "assets/textures/demo.gif" };
TVkImage* tex = scene().resources().resolveTexture( *gpu, opts.m_path, opts );

auto& sprite    = node.emplaceComponent<TSpriteComponent>( tex );
sprite.m_animRef = opts;

// Mesh base / emission override (clones material in TMeshSystem):
mesh->m_baseTextureOverride = TBagAnimatedTextureRef{ "assets/textures/screen.mp4" };
mesh->rebindOverrides( scene().resources(), *gpu );
```

Host package: FFmpeg (`libavformat` / `libavcodec` / `libavutil` / `libswscale`) —
see root [README.md](../README.md). Wire a sprite + media texture the same way (`TAnimatedTexture`).

---



## How to spawn GPU particles

Particles are **GPU-simulated** additive billboards. The CPU only uploads
**emitters**; a compute pass owns a persistent pool (`g_kMaxParticles = 65536`).

```cpp
TSceneNode& node = scene().createNode("Sparks");
node.m_transform.m_translation = { 0.0f, 0.2f, 0.0f };
node.m_transform.setDirty();

auto& emitter           = node.emplaceComponent<TParticleEmitterComponent>();
emitter.m_emitting    = true;
emitter.m_rate        = 80.0f;                 // particles / second
emitter.m_lifetimeMin = 0.35f;
emitter.m_lifetimeMax = 0.9f;
emitter.m_velocityMin = { -0.8f, 1.5f, -0.8f };
emitter.m_velocityMax = { 0.8f, 4.0f, 0.8f };
emitter.m_sizeStart   = { 0.12f, 0.12f };
emitter.m_sizeEnd     = { 0.02f, 0.02f };
emitter.m_colorStart  = { 1.0f, 0.85f, 0.35f, 1.0f };
emitter.m_colorEnd    = { 1.0f, 0.15f, 0.02f, 0.0f };
emitter.m_gravity     = -3.5f;
emitter.m_texture     = mySoftSmoke;           // optional TVkImage* (nullptr = soft white disc)
emitter.m_uvMin       = { 0.0f, 0.0f };        // atlas sub-rect (same as sprites)
emitter.m_uvMax       = { 1.0f, 1.0f };
scene().addChild( &node );

// One-shot burst from a script or UI:
emitter.burst(200);
```

Frame path:

1. `TParticleSystem::populate` decides spawn counts (`rate * dt` + bursts, with the
  simulation step `TPopulateCtx::m_simDt`, 0 while paused) and writes `TFrameState::m_emitters` /
  `m_particleDt` / `m_particleTextures`.
2. `startFrame` → `TVkClusteredRenderer::uploadParticles` fills the emitter SSBO
  and sim UBO.
3. After the forward pass (meshes + sprites), `particle_sim.comp` runs five phases: update the pool (0),
  emit into free slots (1), prefix-sum the per-texture counts (2), scatter the
   flat draw list into one contiguous run per texture (3), and write one
   `VkDrawIndirectCommand` per texture slot (4). Phases 0 and 1 tally
   `TParticleTexBuckets::m_counts` as they append.
4. `particle.vert` / `particle.frag` draw textured soft spherical discs with
  **additive** blend (`SRC_ALPHA` / `ONE`) into HDR (bloom picks them up).
   Textures reuse the sprite descriptor cache (`spriteTextureSet`); one indirect
   draw per registered texture (up to `g_kMaxParticleTextures` = 64). Because the
   sim wrote each slot's `instanceCount`, a draw only touches its own particles —
   unused slots cost nothing and no shader-side texture check is needed.

Limits: `g_kMaxEmitters = 64`. Unlit, no shadows, no depth write. Keep textures
alive (same borrow rules as `TSpriteComponent`).

Drop a `TParticleEmitterComponent` and tune emitter fields in the
Inspector; Renderer shows emitter counts.

---



## How to play sounds

Audio is not part of `TFrameState`. Backend: **miniaudio** (FetchContent). `TApplication` owns a
`TAudioDevice` (`app.audio()`): the engine, the decoded-clip cache (one decode per path), the mix
buses and every voice, so all of it survives scene switches. A scene switch trims the cache
(`trimClips`): clips no live voice plays are dropped. Decoding a clip on first use mid-game stalls
the frame, so the device warns once when that happens while the simulation plays: `preload` the
clips while loading. `TAudioSystem` plays the scene's `TAudioComponent` emitters through it.

```cpp
TAudioDevice& audio = TApplication::get().audio();

// Buses (TAudioBusId, an enum class): the engine makes only "master" (g_kMasterBus); create the
// rest once at startup (idempotent by name).
const TAudioBusId sfx   = audio.createBus( "sfx" );
const TAudioBusId music = audio.createBus( "music" );
audio.setBusVolume( music, 0.6f );

// Fire and forget; reclaimed when done. Past audio.m_maxOneShots (32) the oldest is cut.
audio.playOneShot( "assets/sfx/jump.wav", { .m_position = glm::vec3( 2, 0, 1 ), .m_volume = 0.8f, .m_bus = sfx } );

// Streamed from disk, owned by the device: keeps playing across queueScene until stop().
const TVoiceHandle track = audio.playStream( "assets/music/day.ogg", { .m_volume = 0.5f, .m_looping = true, .m_bus = music } );
audio.stop( track );
```

Scene emitters:

```cpp
TAudioClip* clip = scene().resources().getOrCreateClip( "assets/sfx/fire.wav" );

TSceneNode& node = scene().createNode( "Emitter" );
node.m_transform.m_translation = { 2.0f, 1.5f, 0.0f };
node.m_transform.setDirty();

auto& audio           = node.emplaceComponent<TAudioComponent>( clip );
audio.m_spatial     = true;   // false = 2D / non-positional
audio.m_looping     = false;
audio.m_volume      = 1.0f;
audio.m_minDistance = 1.0f;
audio.m_maxDistance = 40.0f;
audio.m_bus         = "sfx";  // empty = master; resolved when the component is registered
audio.m_playOnStart = false;  // or true to start when the component is registered
scene().addChild( &node );

// Later, from a script or UI:
audio.play();   // restart by default
audio.stop();
```

Behaviour:


| Piece             | Role                                                                   |
| ----------------- | ---------------------------------------------------------------------- |
| `TAudioDevice`    | App-owned engine, clip cache, buses, one-shots, streams, listener; `tick()` once per frame reclaims finished voices |
| `TAudioClip`      | Path to a WAV / FLAC / MP3 / Ogg file (borrowed by emitters, owned by the scene bag) |
| `TAudioComponent` | Per-node emitter — volume, pitch, loop, spatial range, bus, `play` / `stop` |
| `TAudioSystem`    | Creates / stops the emitters' voices on the device in `lateUpdate`      |
| Listener          | Follows the active camera at the start of `TAudioSystem::lateUpdate` (after `computeTransforms`) |


Spatial voices (emitters and positioned one-shots) use **linear attenuation** (miniaudio
`ma_attenuation_model_linear`): gain falls to zero at the max distance, so sounds
go fully silent beyond that range. `m_minDistance` is the distance at which
attenuation begins (full volume inside). Non-spatial (`m_spatial = false`) voices
ignore distance and play at constant volume.

`TAudioSystem` also **culls voices by distance** for CPU savings: when the
listener is farther than `m_maxDistance`, the voice is destroyed but `m_playing`
stays true so looping sounds resume when you re-enter range. Re-creation uses
**hysteresis** at `m_maxDistance * 0.9` to avoid flicker at the boundary. Emitters
with `m_volume <= 0` skip voice creation entirely.

Master volume: the `masterVolume` config key (0..1) sets the master bus at startup; at runtime
`app.audio().setBusVolume( g_kMasterBus, 0.5f )`.

> Changing `m_spatial` while a voice is active recreates (restarts) the voice with the right flags.

---



## How to build UI (ImGui now, HTML later)

UI lives in `src/Tomos/ui/` and is split into two pieces:

- `TUiLayer` — an overlay layer that owns a backend and drives it each frame
(`newFrame` → your UI code → `render` into the frame's command buffer).
In **game** frame output this is a color-only `LOAD` pass over the tonemapped
swapchain. In **editor** frame output the swapchain is cleared and only ImGui
draws (the 3D scene is shown inside a Scene panel via `ImGui::Image`).
- `TUiBackend` — the interface a UI technology implements.
  - `TImGuiBackend` — Dear ImGui docking branch (GLFW + Vulkan dynamic rendering).
  Fetched and built automatically by CMake. Use for debug tools / editors.
  `registerTexture` / `unregisterTexture` wrap `ImGui_ImplVulkan_AddTexture`.
  - A second backend (e.g. HTML/CSS) would implement the same interface; none ships today.



### Adding a debug/tooling overlay

Subclass `TUiLayer`, build widgets in `onUi()`, push as an **overlay**:

```cpp
#include <imgui.h>
#include "Tomos/ui/TImGuiBackend.hh"
#include "Tomos/ui/TUiLayer.hh"

class DebugUiLayer : public TUiLayer {
public:
    DebugUiLayer() : TUiLayer(std::make_unique<TImGuiBackend>(), "DebugUI") {}

    void onUi(float dt) override {
        ImGui::Begin("Stats");
        ImGui::Text("frame %.2f ms", dt * 1000.0f);
        ImGui::End();
    }
};

// in your TApplication subclass, after initGpu():
pushOverlay(std::make_unique<DebugUiLayer>());
```

Rules that keep this correct:

1. **Build UI only inside** `onUi()` (or later in the same frame). Overlays
  update after scene layers, and the ImGui frame starts right before `onUi` —
   calling `ImGui::…` from a scene layer's `onUpdate` hits a not-yet-begun frame.
2. **Push as overlay, not layer**, so it renders after the 3D scene and receives
  events first.
3. **Input capture is automatic**: when any ImGui window is focused / hovered /
  active (not only text fields), `TUiLayer::onEvent` marks all `INPUT` events
   handled so scene layers never see them. For polling, use `TInput` /
   `TInputPoll` with a block callback (e.g. `TImGuiBackend::ioBlocksGameInput()`)
   instead of raw `glfwGetKey`. While the cursor is `Disabled`, ImGui sets
   `ImGuiConfigFlags_NoMouse` so look-around does not hover UI. Tab releases
   the cursor for the editor (fly cam).



### Scene editor (docked debug chrome)

`TSceneEditorLayer` is a full editor shell (ImGui docking + ImGuizmo). It lives in the
separate `TomosEditor` static library, built when `TOMOS_BUILD_EDITOR=ON` (CMake
default). Build without it: `cmake -B build -DTOMOS_BUILD_EDITOR=OFF`. Linking
`TomosEditor` defines the public `TOMOS_EDITOR` macro — gate app includes / overlays
with `#ifdef TOMOS_EDITOR`.

On attach it sets an offscreen `TRenderDestination` (renderer `m_sceneColor`): tonemap writes LDR
`m_sceneColor` sized to the Scene panel (`renderExtent`), the swapchain is cleared
to the editor background, and the Scene panel samples that texture.


| Piece                  | Role                                                                                                           |
| ---------------------- | -------------------------------------------------------------------------------------------------------------- |
| `TSceneEditorLayer`    | DockSpace host, menu (Save/Load, View, Play/Pause), texture sync                                               |
| `TSceneViewportPanel`  | `ImGui::Image` of scene color; ImGuizmo TRS; click-to-pick; overlays                                           |
| `TSceneHierarchyPanel` | Filterable tree; badges; deep duplicate (incl. registered scripts); drag-drop reparent                         |
| `TSceneInspectorPanel` | Name/dynamic/TRS; per component a hand-written editor by registry type, else its reflected fields (`m_editFields`), scripts their registered fields; Add Component / Add Script |
| `TAssetBrowserPanel`   | Filesystem + loaded GPU assets; drag-drop mesh/audio/texture onto nodes                                        |
| `TRendererDebugPanel`  | Debug views, scene counters, lights/draws tables, post FX, camera                                 |
| `TPerformancePanel`    | Debug-only CPU/GPU timings, frame memory, scene counts (View → Performance; Capture toggle)         |
| `TPhysicsDebugPanel`   | Gravity, step stats, body/collider lists, overlay toggles                                                      |
| `TConsolePanel`        | `TLogger` ring buffer (level filter / clear)                                                                   |
| `TDebugDraw`           | World AABB/line projection into the Scene panel rect                                                           |
| `TSceneSerializer`     | JSON save/load (`assets` preamble + `children` tree)                                                           |
| `TComponentRegistry`   | Factory + serialize for camera/light/mesh/skinnedMesh/animator/sprite/particleEmitter/audio/rigidBody/collider/spring |
| `TScriptRegistry`      | Script factories by type name (`FlyCamera`, …) for serializer + inspector                                      |
| `TSceneResourceBag`    | Owned by `TScene` (`scene.resources()`): audio clips + loose textures                                          |


**Performance panel (Debug only):** compiled out when `TOMOS_DEBUG=0` (Release /
RelWithDebInfo). Instrumentation uses `TOMOS_PROFILE_SCOPE` /
`TOMOS_PROFILE_GPU_*` macros in `Tomos/util/profile/TProfile.hh` — no-ops in
Release. In Debug, capture defaults **off**; opening View → Performance (or
checking **Capture**) enables CPU scopes + lazy `VkQueryPool` timestamps. Closing
the panel or unchecking Capture turns measurement off again. FPS header uses
`realDt` with EMA smoothing; **Freeze** holds the last snapshot. GPU pass times
are from the prior completed submission (query readback after the in-flight
fence). Frame-arena stats replace the old periodic `[FrameMem]` console spam
(console still logs heap probes over 64 KiB, counted per thread).

**Present / render extent:** `TVkGpu::renderExtent()` drives HDR/depth/post and
camera aspect. Swapchain extent stays at the window size. Without the editor
overlay, tonemap targets the swapchain via `TRenderDestination` (default).
Config `presentMode` (`fifo` / `mailbox` / `immediate`) controls `VkPresentModeKHR`.
Config `windowMode` (`windowed` / `borderless` / `exclusive`) controls the OS window.

**Play / Pause:** menu bar Play/Pause button (Space is unbound — fly-cam uses
it for move-up). Toggles `TSceneManager::setSimulationPlaying` /
`isSimulationPlaying` via `TSceneEditorContext::syncSimulationFlag`, which also
calls `TTime::setPaused(!playing)` so shader / wall-clock `dt` freezes with ECS.
When paused, each system runs only the phases its `pausedPhases()` lists: animation and animated
textures keep `update`, the camera and mesh (bones) systems keep `lateUpdate`, so
clips/GIFs preview in edit mode with a valid active camera; scripts, physics and audio stop, layer
events no longer reach the systems, and transforms and `TFrameState` populate as usual. Animated texture
uploads are fence-gated (`frameNumber + g_kFramesInFlight`) so GIF/video frame
flips may trail by up to a few display frames under load — that is intentional,
not one-frame SSBO lag.

**Gizmos / picking:** Translate/Rotate/Scale (toolbar or Q/W → Translate, E →
Rotate, R → Scale). Left-click in
the Scene image (when not over a gizmo) raycasts mesh/collider AABBs with a
`screenToWorldRay( m_viewProjInv, ndc )` ray (`util/math/TRay.hh`). Physics collider/velocity overlays draw in the panel.
ImGuizmo gets a copy of `m_proj` with the Vulkan Y flip undone (OpenGL NDC);
rendering and picking keep Vulkan Y-down.

**Scene JSON** stores assets, the node tree, and components — including
scripts registered in `TScriptRegistry` with reflected public fields:

`{ "type": "script", "script": "<name>", "camera": 12, "moveSpeed": 8.0 }`.

Wire-up:

```cpp
TScriptRegistry::get().registerType<FlyCameraScript>("FlyCamera");

auto layer = std::make_unique<MySceneLayer>();
auto* ptr  = layer.get();
pushLayer(std::move(layer));

auto editor = std::make_unique<TSceneEditorLayer>(ptr->scene(), "assets/scenes/level.json");
// Optional: only for app-specific glue (globals, blend setup). Scripts restore from JSON.
editor->context().m_afterLoad = [ptr] { ptr->bindGameplayHooks(); };
pushOverlay(std::move(editor));
```

`TScriptRegistry::registerType<T>("Name")` also records the name for `T`, so
`TScript::typeName()` returns it and instances created with
`TScriptComponent::make<T>()` round-trip without an override. Put persisted tunables /
`TNodeHandle`s on **public** members; keep input caches private (not reflected).
Load also accepts a node-level shorthand `"script": "FlyCamera"`.

JSON sketch:

```json
{
  "assets": [ { "name": "Character", "path": "assets/character.glb" } ],
  "children": [ { "id": 12, "name": "Camera", "transform": { "t": [0,1.8,3], "r": […], "s": [1,1,1] },
                  "components": [
                    { "type": "camera", … },
                    { "type": "script", "script": "FlyCamera", "moveSpeed": 8.0 }
                  ],
                  "children": [] } ]
}
```

**Scripts:** registered types serialize/restore automatically (type name + public
fields). Unregistered scripts (empty `typeName()`) are skipped on save — use
optional `m_afterLoad` for those, or for non-script glue (e.g. emitter pointer +
Idle↔Walk blend graph).

**Borrowed resources:** meshes/materials/clips resolve from flattened ref fields
(`asset` / `meshIdx` / `materialIdx` / `clip`). Audio/sprite/particle textures use
`TBagAnimatedTextureRef` / `TBagAudioRef` paths in `TScene::resources()` (survive
`deactivate()`, destroyed with the scene). `TSceneSerializer` save/load uses that
bag automatically — no separate bag argument. `assets[]` on save collects mesh
refs and animator clips (including state-machine state clips).

Default editor scene path is yours (e.g. `assets/scenes/level.json`). Startup always
procedural-spawns; Scene → Save / Load is menu-only (Ctrl+S is unbound because
fly-cam uses Ctrl for descend). The directory is created on first save.

### Adding another UI backend later

Implement `TUiBackend` (ImGui is the reference). Drive it with a `TUiLayer`
overlay the same way — no engine changes needed. A game can run multiple UI
layers side by side.

---



## File map (where to look)

```
src/Tomos/
├── core/
│   ├── app/TApplication.*          # main loop
│   ├── input/TInput.*              # key poll + optional block predicate
│   ├── input/TActionMap.*          # named actions → keys / axes, polled once per frame
│   ├── events/                     # TEvent / TEventOf, window, key, mouse, char, drop, gamepad
│   ├── window/                     # TWindow (GLFW) + TWindowMode
│   ├── layers/TSceneLayer.*        # scene + default systems + ECS phases
│   ├── scene/                      # TScene, TSceneNode, TSceneManager, bag, TSceneSerializer
│   └── ecs/TECS.*
├── systems/
│   ├── TSystem.hh / TSystemOrder.hh  # system interface, phases, built-in order
│   ├── TComponentRegistry.*        # editor factory + JSON component codecs + inspector hooks
│   ├── camera/                     # view / proj → TFrameState
│   ├── mesh/                       # draw calls + bone matrices + TMeshPrimitives
│   ├── animation/                  # clips + animator playback
│   ├── light/                      # lights + shadow VPs
│   ├── sprite/                     # world billboards → sprite batches
│   ├── texture/                    # TAnimatedTextureSystem (GIF/WebP/video)
│   ├── particle/                   # GPU additive emitters → TFrameState
│   ├── audio/                      # TAudioDevice (app) + TAudioClip + emitters (miniaudio)
│   ├── physics/                    # rigid body + collider + spring (fixed timestep), TPhysicsShapes
│   ├── script/                     # gameplay hooks + TScriptRegistry
│   └── asset/                      # TAssetHandles + TAssetSystem + TGltfLoader + TAssetLoadQueue
├── ui/
│   ├── TUiBackend.hh               # backend interface
│   ├── TUiLayer.*                  # overlay layer driving a backend
│   ├── TImGuiBackend.*             # Dear ImGui (debug / tooling)
│   └── editor/                     # docked scene editor (TomosEditor, TOMOS_BUILD_EDITOR)
├── util/
│   ├── config/TConfig.hh           # tomos.json via TConfigManager (+ game sections)
│   ├── hash/TStringHash.hh         # transparent string hash, TStringMap
│   ├── image/TImageLoad.*          # CPU image decode (stb)
│   ├── logger/TLogger.*            # leveled log + ring buffer (Console panel)
│   ├── memory/                     # TArena / TFrameAllocator / TLevelStore / handles
│   ├── path/TPath.*                # asset-root resolve (binary dir / tomos.json)
│   ├── reflect/                    # C++26 reflection helpers (enum/fields/ImGui/JSON)
│   ├── time/TTime.*                # pause-aware clock (dt / fixedDt / elapsed)
│   ├── math/TFrustum.hh            # AABB + frustum plane tests (Vulkan 0–1 Z)
│   ├── math/TRay.hh                # TRay, screenToWorldRay, worldToNdc
│   ├── text/TUtf8.hh               # decodeUtf8
│   ├── math/TPointShadow.hh        # point-light cubemap face VPs (CPU)
│   ├── math/TDirShadow.hh          # directional CSM splits + cascade VPs (CPU)
│   └── transform/TTransform.*
└── gpu/
    ├── TRenderLimits.hh            # shared CPU/GPU soft caps (no Vulkan types)
    ├── TGpuEnums.hh                # buffer / image usage + format enums
    ├── TBillboardMode.hh           # sprite orientation enum
    └── vulkan/
        ├── TVkGpu.*                # device + frame loop (+ .Swapchain / .Upload TUs)
        ├── TVkPass.hh              # TFrameState + GPU structs
        ├── TRenderDestination.hh   # tonemap target (swapchain or offscreen)
        ├── TMeshTechnique.*        # technique ids / descs + shared PSO factory
        ├── TVkMaterial.* / TVkMesh.*  # mesh includes local AABB
        ├── renderer/TVkClusteredRenderer.*  # + .Pipelines / .Record TUs
        ├── renderer/TRenderHook.hh # custom draws inside the forward pass
        ├── post/                   # TPostStack + fog / bloom / tonemap
        └── shaders/                # GLSL sources (post + sprite + common/*.glsl)
README.md                          # submodule + tomos_deploy_runtime
docs/DEVELOPING.md                  # this file
```

---



## Checklist: “I want to…”


| Goal                          | First touch                                          | Then                                                                          |
| ----------------------------- | ---------------------------------------------------- | ----------------------------------------------------------------------------- |
| New level / prop              | `decodeCpu` → `uploadGpu` → `registerAsset` → `instantiate` | Place camera / lights                                                  |
| Move / animate something      | `TScript` on the node                                | Or `TAnimatorComponent` for skinned clips                                     |
| Play a skeletal clip          | Load skinned glTF + `TAnimatorComponent::play`       | Inspector: Animator component                                                 |
| Brighter / different lighting | `TLightComponent` in the layer                       | Tune intensity / range / cones                                                |
| Change PBR look globally      | `forward.frag`                                       | Rebuild shaders                                                               |
| New mesh shading look         | Recipe D — game GLSL + `registerMeshTechnique`       | Assign `m_technique` on material                                              |
| Draw inside the forward pass  | Recipe E — `TRenderHook` + `addRenderHook`           | Feed it from your system's `populate`                                         |
| New material texture slot     | `TVkMaterial` + set-1 layout + frag                  | Optional glTF loader wiring                                                   |
| New full-screen effect        | Implement `TPostEffect`, `postStack().add(...)`      | Works from game code, also after startup                                      |
| Billboard / world sprite      | `TSpriteComponent` on a node                         | Texture optional (white default)                                              |
| Sprite sheet animation        | `TSpriteComponent::m_flipbook`                       | No script needed                                                              |
| Additive particles            | `TParticleEmitterComponent` on a node                | Optional `m_texture` / UV atlas; `burst()`                                    |
| Play a sound                  | `TAudioClip` + `TAudioComponent`, or `app.audio().playOneShot` | Spatial or 2D; listener = camera; buses; `playStream` for music |
| Pick / line of sight          | `TCameraSystem::screenRay` + `TPhysicsSystem::raycast` | `overlapSphere` for areas                                                   |
| Debug / editor UI             | `TSceneEditorLayer` or subclass `TUiLayer`           | Docked Scene/Hierarchy/Inspector/Renderer/Physics/Console; or custom `onUi()` |
| Custom UI backend             | Implement `TUiBackend`, wrap in `TUiLayer`           | Same overlay path as ImGui                                                    |
| Cull off-screen meshes        | Already on (`TMeshSystem` + `TVkMesh::m_aabb`)       | Check debug “frustum-culled” count                                            |
| Physics / rigid bodies        | `TRigidBodyComponent` + `TColliderComponent` + `TSpringComponent` | Fixed step in `TPhysicsSystem`; don't put in renderer                  |
| Switch rendering technique    | New renderer class, swap in `TVkGpu`                 | Same `TFrameState` contract                                                   |
| Async glTF load               | `TAssetLoadQueue::requestLoad` + `tick`              | `instantiate` when Ready; see [Recipes](#recipes-api-snippets)                |
| Named input actions           | `TActionMap` `action` + bind, `poll` once per frame  | Contexts are bits: `g_gameplay` / `g_ui` / `user(n)`; bindings save as `TActionBindings` |
| Game settings in tomos.json   | `configManager().section<T>( "key" )`                | Any reflected aggregate; `save()` writes it                                   |
| Primitive meshes              | `TMeshPrimitives::makeBox` / `makePlane` / `makeUVSphere` | Or `boxAsset` / `sphereAsset` for named, saveable assets                 |
| Switch scenes                 | `sceneManager().queueScene(...)`                     | Engine registers default systems at `switchPoint`                             |


---



## Recipes (API snippets)

### Async glTF — `TAssetLoadQueue`

```cpp
auto& queue = TApplication::get().assetLoadQueue();
queue.setGpu(TApplication::get().gpu());

auto handle = queue.requestLoad("assets/props/crate.glb", "Crate");
queue.onComplete(handle, [](TAssetLoadStatus s) {
    if (s == TAssetLoadStatus::Failed) { /* log */ }
});

// Each frame (main thread):
queue.tick(scene());
if (queue.isReady(handle)) {
    // Safe to call repeatedly — each call spawns an independent prefab instance.
    if (TSceneNode* root = queue.instantiate(handle, scene(), &scene()))
        (void)root;
}
```

Workers decode; GPU upload + registry happen on `tick` (no auto-spawn).
`instantiate` builds a fresh hierarchy from the retained prefab template.

### Named actions — `TActionMap`

```cpp
TActionMap actions;
const TActionId jump  = actions.action("Jump");   // interned once; queries by id are O(1)
const TActionId moveX = actions.action("MoveX");
actions.bindKey(jump, GLFW_KEY_SPACE);
actions.bindKeyAxis(moveX, GLFW_KEY_A, GLFW_KEY_D);
actions.bindGamepadAxis(moveX, GLFW_GAMEPAD_AXIS_LEFT_X);
actions.setBlock(&TImGuiBackend::ioBlocksGameInput);  // read as released while UI has input

// Once per frame (a script's update), then query:
actions.poll(window);
if (actions.pressed(jump)) body.m_linearVelocity.y = 6.0f;
float x = actions.value(moveX);  // string_view overloads too: actions.value("MoveX")
```

Contexts are bits (`TInputContext::g_gameplay`, `g_ui`, `g_any`, game ones from `user( n )`); a
binding applies while its contexts overlap `setActiveContexts( mask )`, so several can be active.
Edges follow the raw device state, so a key held while blocked does not fire on unblock.
`bindings()` / `setBindings()` exchange a `TActionBindings` (reflected), e.g. with a config
section for rebinding.

### Primitive meshes — `TMeshPrimitives`

```cpp
auto boxMesh = TMeshPrimitives::makeBox(*gpu);       // keep alive
auto& floor  = scene().createNode("Floor");
floor.emplaceComponent<TMeshComponent>(boxMesh.get(), material);
floor.m_transform.setScale({ 8.0f, 0.25f, 8.0f });
scene().addChild(&floor);
```

Also `makePlane` and `makeUVSphere(gpu, segments, rings)`.

For a placeholder that should survive save/load, register it as a named asset instead:

```cpp
TVkMaterialDesc mat{};
mat.m_baseColorFactor = { 0.9f, 0.3f, 0.2f, 1.0f };
if (TGpuAsset* box = TMeshPrimitives::boxAsset(*gpu, app.assetSystem(), "MyGame.Crate", mat))
    node.emplaceComponent<TMeshComponent>(box->mesh(0), box->material(0));
```

### Config — `tomos.json`

`TApplication` loads `tomos.json` (or a path you pass / `TPath::setConfigPath`) via
`TConfigManager`. Defaults apply when the file is missing; `configManager().save()`
writes current values.

```json
{
  "windowWidth": 1920,
  "windowHeight": 1080,
  "windowTitle": "My Game",
  "windowMode": "windowed",
  "presentMode": "mailbox"
}
```

`windowMode`: `windowed` / `borderless` / `exclusive`. `presentMode`: `fifo` /
`mailbox` / `immediate`. Both are enum properties (`TWindowMode`, `TPresentPolicy`) stored as those
lowercase names. `masterVolume` (0..1) sets the master audio bus. Access live values with
`app.config().m_presentMode` etc.

Game settings live in **sections**: any reflected aggregate, under its own key.

```cpp
struct GameSettings { float m_mouseSensitivity = 1.0f; bool m_showHints = true; };

auto& settings = app.configManager().section<GameSettings>( "game" );  // loaded from the file on first use
settings.m_showHints = false;
app.configManager().save();  // engine keys at the root, "game": { ... }; keys nobody read are kept
```

### Scene switch — `queueScene` / `switchPoint`

```cpp
TApplication::get().sceneManager().queueScene([] {
    return std::make_shared<TScene>("Level2");
});
// End of frame: TApplication calls switchPoint(), which replaces the scene,
// registers default systems (same set as TSceneLayer::onAttach), and activates it.
```

Spawn content in the factory or on the next attach/hook after the switch. Do not
keep raw pointers into the old scene’s level store across `switchPoint`.


---



## Gotchas

1. **Assets must stay alive.** Draw calls hold raw pointers into `TGpuAsset` / your storage. Register glTF packages with `TAssetSystem` (or keep them as members of your layer). Ad-hoc scene textures/audio belong in `TScene::resources()`.
2. **Populate in `onRender`, after `startFrame`.** `TSceneLayer` already does this
  (so editor overlays can edit TRS in the same frame). GPU buffers this frame
   hold the previous populate; custom layers should follow the same order.
3. **Shader ↔ C++ layout sync.** Changing a UBO/SSBO field without updating both sides is the #1 silent render bug. Rebuild + relaunch after shader or layout changes — layout mismatches still break silently.
4. **Per-material face cull.** Forward/skinned pipelines use dynamic cull mode:
  back-face cull when `TVkMaterial::doubleSided()` is false, none when true
   (glTF `doubleSided`). Front face is CCW. `forward.frag` still flips normals
   toward the camera so double-sided faces light correctly. Shadows stay
   cull-none so thin foliage doesn’t leak light.
5. **Blend is sorted, not OIT.** `TMatAlpha::Blend` draws back-to-front by the
  farthest world-AABB corner from the camera (falls back to the instance
   translation), with alpha blending and no depth writes. Overlapping
   translucent surfaces can still look wrong — use Mask for cutouts when possible.
6. **Point lights cast cubemap shadows** when `m_castShadow` is set: six
  consecutive shadow-array layers, face VPs from `TPointShadow.hh`. Spot uses one layer; directional uses **4 CSM
   cascades** (`TDirShadow.hh`) fitted to the camera frustum along the light
   direction. Direction / spot direction comes from the node's local **-Z**.
   Rotate the sun for aim; translating the sun node does not move the
   directional shadow volume (gizmo-only).
7. **Validation layers.** Enable them only in Debug (`TOMOS_DEBUG`);
  Release turns them off for usable profiles. Fix every validation ERROR in
   Debug before chasing “why is it dark.”
8. **ImGui only in `onUi()`.** `TUiLayer` begins the ImGui frame then asserts
  `TImGuiBackend::withinUiFrame()` before `onUi()`. Scene layers update earlier —
   calling `ImGui::…` there hits a not-yet-begun (or already-ended) frame.
   Prefer `TImGuiBackend::assertWithinUiFrame()` at the top of custom UI code.
9. **Sprite sorting is mode-specific.** Cutout sprites sort by texture only
  (depth write handles order). Blend sprites sort **back-to-front** by camera
   distance, then consecutive same-texture runs batch. Overlapping translucent
   sprites are approximate; use cutout / opaque when you can.
10. **Vulkan projection.** Y is flipped (`proj[1][1] *= -1`) and depth is 0–1.
  Frustum cull / fog depend on this.
11. **Opaque meshes batch by mesh+material.** Blend draws stay one instance each
  so they can sort. Shared mesh+material opaque instances become one
    `vkCmdDraw*` with `m_instanceCount > 1`.
12. **Don’t put dynamics on animated joints.** Animation runs after physics and
  overwrites joint locals — a rigid body on the same node fights the clip every
   frame. Keep dynamics on non-animated roots (or kinematic proxies).
13. **Collision Enter/Stay can fire per fixed substep** (up to 8×/frame with the
  default max substeps). Debounce gameplay reactions if you only want once per
   display frame.
14. **FIF targets are per-slot now** for HDR/depth, sceneColor, shadow atlas,
  and bloom mips. Particle state uses a **prev-slot ring** (true N−1) with
  prev→curr copy before sim. Material UBOs are per-FIF
  (`descriptorSet(frameIndex)`); animated textures fence-gate `updateImage`
  rather than double-buffering the sampled view.
15. **Sprite descriptor caches** key by view+sampler (not `TVkImage*`) and
  `forgetTexture` on retire. Still avoid mutating a view/sampler while an
  in-flight frame holds a set that references it — prefer retire + new image.
16. **GLSL `#define` caps** (clusters, lights, bones, …) must stay hand-synced
  with `TRenderLimits.hh` — there is no codegen bridge yet.
17. **Forces are per frame**: see [Physics](#forces-per-frame).
18. **Animated textures need a mark**: a custom system drawing bag textures calls `markTextureUsed`,
  see [Animated textures](#animated-textures-gif--webp--video).

---



## Suggested learning path on *this* codebase

1. Wire a minimal game (`TApplication` + `TSceneLayer`) and load a glTF via `TGltfLoader`.
2. Write a tiny `TScript` that orbits a fill light.
3. Change ambient in `forward.frag`, or bloom/fog sliders in the debug UI.
4. Add a `m_emissiveBoost` float to the material UBO and pipe it through — or live-tune
  with `TVkMaterial::setEmissionFactor` from ImGui.
5. Open the Hierarchy / Inspector overlays — add a light node and tune intensity live.
6. Attach a `TSpriteComponent` with a real texture (load a `TVkImage`) and try the three billboard modes.
7. Drop a `TParticleEmitterComponent` near a light and tweak rate / colors from the Inspector.
8. Scene → Save, then Scene → Load to confirm your scene JSON round-trips the graph.
9. Add a tiny `TPostEffect` (e.g. grayscale) from game code with `postStack().add(...)`.
10. Only then attempt a new scene pass inside `TVkClusteredRenderer`.

That order keeps you on the safe side of the `TFrameState` boundary until you actually need new GPU stages.