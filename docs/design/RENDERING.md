# Rendering

Rune Engine renders the scene with a client-only Vulkan renderer (`Core/Platform/Client/Renderer/`). The editor and standalone player both render the scene to an **offscreen viewport texture** and present it through an ImGui image; ImGui itself renders the surrounding editor UI or full-window game view.

## Renderer Components

| Component | Location | Responsibility |
|-----------|----------|----------------|
| `Renderer` | `Renderer/VulkanRenderer.*`, `Renderer/Core/*` | Vulkan instance/device/queues, swapchain for ImGui presentation, memory allocator (VMA), descriptor/pipeline helpers |
| `ViewportRenderer` | `Renderer/Core/ViewportRenderer.*` | Offscreen color/depth targets, shadow map, depth prepass, SSAO, GI, scene color snapshot, render pass orchestration, mesh draw collection, physics debug overlay hookup |
| `LightingPipeline` | `Renderer/Core/LightingPipeline.*` | Shared render pass objects and all mesh lighting/shadow/depth/sky/SSAO/GI pipelines |
| `ColliderRenderer` | `Renderer/Core/ColliderRenderer.*` | Debug wireframe rendering of colliders/constraints |
| `ViewportResources` (internal) | `ViewportRenderer.cpp` | Descriptor sets, scene/material/skinning/lighting uniform buffers, per-frame descriptor updates |
| Shaders | `Shaders/*.glsl`, `Shaders/*.spv` | GLSL sources and checked-in SPIR-V modules copied next to `Client` |

The editor camera is independent of scene cameras. Both editor and player ask `ViewportRenderer` for the active camera: during Play, `SceneCameraGet` builds a camera from the primary `CameraComponent`; otherwise the editor's orbit camera is used.

## Lighting Methods

`LightingMethod` selects one fragment shader; all methods share the same render passes, vertex shader and descriptor layouts, so switching methods only rebinds pipelines.

| Method | Fragment shader | Notes |
|--------|-----------------|-------|
| `Unlit` | `MeshUnlitFragment.spv` | Flat/emission-style output, no lights; skips GI. |
| `Lambert` | `MeshLambertFragment.spv` | Diffuse lighting. |
| `BlinnPhong` | `MeshBlinnPhongFragment.spv` | Classic specular lighting. |
| `PBR` | `MeshPBRFragment.spv` | Metallic-roughness PBR with textures, shadows, IBL, SSAO and GI hooks. |
| `Full BSDF` | `MeshFullBSDFFragment.spv` | Extended glTF `KHR_materials_*` BSDF (details below), transmission/refraction and diffuse transmission. |

Each method has pipeline variants for:

- **Pass**: `Opaque` (opaque pass, depth test+write), `Solid` (transparent pass, opaque replacement with depth test+write for transmissive materials), `Blend` (transparent pass, alpha blending without depth writes).
- **Cull mode**: `Back`, `Front`, `None` (front-face culling/`None` is used for double-sided materials and refraction ordering).

The editor's **Renderer** menu switches the active method, toggles **Full BSDF Pipeline** (Full BSDF ↔ PBR), and shows pipeline readiness (`Lighting`, `Active`, `Debug`).

## Materials

`MaterialAsset` stores factors, alpha mode, double-sidedness, texture slots and UV transforms. `MaterialUniforms` (std140, 784 bytes) is uploaded per material descriptor set; texture bindings follow `MaterialTextureSlot` order:

0. Base color
1. Metallic-roughness
2. Normal
3. Emissive
4. Occlusion
5. Specular
6. Specular color
7. Clearcoat
8. Clearcoat roughness
9. Clearcoat normal
10. Sheen color
11. Sheen roughness
12. Anisotropy
13. Transmission
14. Thickness
15. Diffuse transmission
16. Diffuse transmission color
17. Iridescence
18. Iridescence thickness

Material descriptor layout: slots 0–2 use bindings 0–2; binding 3 is the `MaterialUniforms` UBO; slots 3–18 use bindings 4–19. Unbound textures fall back to the asset registry's 1×1 white default texture and the corresponding `TextureFlags` bit is cleared.

Supported glTF material features (imported and editable/overridable):

- Core: base color factor/texture, metallic/roughness factors/texture, normal map + scale, emissive factor + strength + texture, occlusion texture + strength, alpha mode (`Opaque`, `Mask`, `Blend`) and cutoff, double-sided flag, unlit (`KHR_materials_unlit`).
- Extensions: specular factor/color, anisotropy strength/rotation, sheen color/roughness, clearcoat factor/roughness and maps, diffuse transmission factor/color, transmission factor/map, IOR, volume thickness/attenuation color/distance, iridescence factor/IOR/thickness range/maps, dispersion.
- Per-texture `KHR_texture_transform` (offset, scale, rotation) and UV set selection (0 or 1). `Vertex` carries `texCoord` and `texCoord1`.
- Legacy glTF specular-glossiness: scalar factors are converted where present; a specular-glossiness texture logs a warning and is not fully converted.

An entity's `MeshComponent::MaterialOverrides` can override a model material by `AssetId` with a complete `MaterialAsset` value; overrides are used to build per-entity material descriptor sets and are serialized in scenes.

## Scene Uniforms and Lights

`SceneUniforms` (std140, 560 bytes) provides:

- `CameraPosition`, `AmbientColor`, `ViewProjection`, `InverseViewProjection`.
- Up to **8 directional lights** (`MaxDirectionalLights = 8`): direction/intensity and color, populated from entities with `LightComponent`.
- Shadow parameters: `ShadowViewProjection`, shadow enable/depth bias/normal bias/texel size.
- Environment/IBL parameters: enabled flag, prefiltered max mip, environment intensity.
- SSAO parameters: enabled, world radius, bias, intensity.
- GI parameters: max ray distance, intensity.

Additional descriptor sets:

- **Material set** — material UBO + 19 texture bindings.
- **Skinning set** — bone matrices for skinned meshes.
- **Scene descriptor set** — scene uniforms, shadow map, environment/IBL textures, SSAO/GI targets as applicable.

## Pass Order

`ViewportRenderer::Render` rebuilds draw items from the scene every frame and records passes in this order:

1. **Directional shadow map** (2048×2048 depth-only)
   - Enabled when shadow-casting meshes have bounds and a primary directional light exists.
   - `ShadowFrameCompute` fits an orthographic shadow projection to caster bounds.
   - Casters: all opaque items plus transmissive `Solid` items; alpha-masked fragments are discarded in the shadow shader. Double-sided materials disable culling.
   - Depth-only pipeline with configurable cull mode (`Back`/`None`).
2. **Depth prepass** (main depth target)
   - Clears depth and writes depth for opaque meshes so SSAO can sample scene depth; double-sided/back-face culling matches material settings.
3. **SSAO**
   - Full-screen pass (`SsaoFragment.spv`) reading main depth.
   - Radius scales with opaque scene extent (`clamp(extent * 0.05, 0.03, 0.5)`), with bias and intensity derived accordingly; rendered only when opaque items and caster bounds exist.
   - Output is a single-channel AO target sampled by color passes.
4. **Opaque pass**
   - Clears color to dark gray (`0.07, 0.08, 0.10`) and loads depth/AO.
   - Draws the **environment sky** full-screen (`SkyPipelineGet`), then opaque meshes sorted **front-to-back** by approximate depth for early-Z.
   - Opaque items are materials that are not alpha-blended/transmissive; transmissive `FullBSDF` materials are classified as `Solid` and rendered in the transparent pass.
   - Color target is then copied to the **scene color snapshot** (`m_SceneColorCopyImage`) for refraction.
5. **Screen-space GI + reflections** (optional, Renderer menu **Global Illumination (SSR + SSGI)**)
   - Skipped for `Unlit`.
   - Raw half-float pass traces screen-space rays against the opaque color snapshot, depth and G-buffer (normal+roughness, albedo+metallic, occlusion+flags), producing a noisy GI/reflection delta.
   - Additive composite pass blurs/composites the delta onto the opaque color target before transparent objects.
   - GI max distance scales with scene extent (`clamp(extent * 2, 1.5, 12)` at the time of this document), intensity 1.0.
6. **Transparent pass**
   - Sorted **back-to-front**; loads color/depth/attachments, ends in shader-readable layout so color snapshots can be taken between layers.
   - **Blend** items: alpha-blended, depth test without depth writes; double-sided blends draw back faces then front faces.
   - **Solid** items (Full BSDF transmissive materials with `transmissionFactor > 0`): depth test+write; sample the scene color snapshot for refraction. Double-sided transmissive meshes draw back faces, refresh the snapshot, then draw front faces.
   - The snapshot is refreshed lazily between refracting layers (and after GI) so deeper transparent layers appear in refraction/transparency.
7. **Physics debug overlay** (when enabled)
   - `ColliderRenderer` draws collider/constraint wireframes in viewport space using live ECS collider/constraint settings every frame, colored by body/collider type:
     - Green — static
     - Blue — kinematic
     - Orange — dynamic
     - Purple — bone colliders
   - Settings (`PhysicsDebugSettings`): `Enabled`, `Bones`, `Colliders`, `BoneColliders`, `Constraints`, `ConstraintAxes`; toggled from **Renderer > Physics Debug**. Convex hull colliders draw their hull face edges (falling back to an AABB wireframe when degenerate).
   - Asset Editor viewports force `SelectionOnly` so only the selected bone's bone marker, colliders and referencing constraints draw; solver-driven entities suppress their entity compound collider overlay unless a constraint references the entity.

Finally, the ImGui layer displays the viewport color image (or full-window player view). The swapchain and ImGui backend render UI over it.

## Skinning and Animation Rendering

- `ModelAsset` owns `ModelMesh` instances with local transforms and optional skeleton assignment. An entity's `MeshComponent::Model` instances that model.
- Skinning uses `SkeletonAsset` (joint hierarchy, inverse bind matrices, precomputed parent-before-child evaluation order) and `AnimationAsset` clips (translation/rotation/scale channels with step, linear and cubic-spline interpolation).
- `EvaluateSkeletonJointWorldMatrices` and `EvaluateSkeletonSkinMatrices` in `Animation/AnimationSampler.*` evaluate poses; per-entity `AnimationComponent::BoneOverrides` apply runtime local joint overrides after sampling (used by physics solvers) without mutating shared skeleton assets.
- Editor-saved bone reparent edits are stored as `SkeletonJoint::localOffset` applied after sampling before bone overrides, preserving the edited bone's world transform.
- Animation time advancement is done by the editor/player layer before scripts and physics (see [ARCHITECTURE.md](ARCHITECTURE.md)); playback continues in edit mode while `AnimationComponent::Playing` is true.

## Shaders

| Shader | Role |
|--------|------|
| `MeshVertex` | Vertex transform, normal/tangent, UV0/UV1, skinning palette lookup, push constants (`Model`, `ViewProjection`) |
| `MeshUnlitFragment`, `MeshLambertFragment`, `MeshBlinnPhongFragment`, `MeshPBRFragment`, `MeshFullBSDFFragment` | Lighting methods (`+ *Transparent` variants for the transparent pass) |
| `ShadowFragment` | Depth-only shadow casting with alpha-mask discard |
| `SkyVertex`, `SkyFragment` | Full-screen environment/sky background |
| `SsaoFragment` | Screen-space ambient occlusion from depth |
| `GiFragment`, `GiCompositeFragment` | Raw SSGI/SSR trace and additive blurred composite |
| `ColliderVertex`, `ColliderFragment` | Physics debug wireframes |
| `DebugVertex`, `DebugFragment` | Debug line rendering |
| `LightingCommon`, `SceneCommon` | Shared GLSL helpers/bindings |

`.spv` files are checked in and copied to `Binaries/<platform>/<Config>/Client/Shaders/`; `glslc` must be run manually when changing GLSL (see [BUILDING.md](../BUILDING.md)).

## Material / Rendering Limitations

- Lighting is directional-light based (up to 8); point/spot lights are not implemented.
- Shadows use a single 2048² directional depth map fitted to caster bounds; no cascaded shadow maps, point-light shadows or contact shadows.
- SSAO and SSGI/SSR are screen-space; effects off-screen, behind the camera or disoccluded are approximated or absent; SSR/SSGI are toggled together.
- There is no ray tracing, MSAA/anti-aliasing pass, motion blur, bloom, tone mapping UI or post-process stack beyond the built-in passes.
- Shader hot reload is not automated; rebuild and restart after compiling `.spv` files.
- The renderer does not batch draws; each primitive is submitted with a material/skinning descriptor set and push constants. Draw item collection allocates per frame.
- `Full BSDF` transmission/refraction uses a single scene-color snapshot; nested/multi-layer refraction is approximated and only full-transmissive solids update the snapshot between layers.

---

*Last updated: 2026-12-27*
