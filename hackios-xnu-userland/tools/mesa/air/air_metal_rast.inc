/* Dynamic rasterizer state cache, included into air_metal.c alongside air_metal_alpha.inc.
 *
 * Metal keeps cull mode, front-facing winding, triangle fill mode, depth bias, scissor,
 * provoking vertex, and OpenGL clip volume on the render encoder rather than on the pipeline
 * state object, while Gallium folds all of them into one pipe_rasterizer_state CSO. Build
 * rasterizer CSOs lazily per draw and keep an 8-slot LRU cache per render pipeline.
 *
 * Polarity contract: air_metal_render_draw.inc uses a negative-Y viewport (top-left origin,
 * matching Metal window coordinates). Across Apple Metal, freedreno A8XX (GRAS_SU_CNTL.front_cw
 * = !front_ccw), Turnip, llvmpipe, and softpipe, MTLWindingClockwise (0) maps to front_ccw = 0
 * and MTLWindingCounterClockwise (1) maps to front_ccw = 1.
 */

#define RWA_RAST_STATE_CACHE 8

static_assert(ARRAY_SIZE(((struct rwa_render *)0)->rast_states) == RWA_RAST_STATE_CACHE,
              "struct rwa_render.rast_states size must match RWA_RAST_STATE_CACHE");

static float
rast_norm_float(float v, uint32_t *bits_out)
{
   /* Collapse -0.0f and NaN to +0.0f so equivalent zero states hit the same cache slot and
    * non-finite inputs never leak into hardware polygon-offset registers.
    */
   if (!(v == v) || v == 0.0f)
      v = 0.0f;
   uint32_t bits;
   memcpy(&bits, &v, sizeof(bits));
   *bits_out = bits;
   return v;
}

static void
rast_delete_cso(struct rwa_device *device, void *cso)
{
   if (!cso)
      return;
   struct pipe_context *pipe = device->pipe;
   pipe->bind_rasterizer_state(pipe, NULL);
   state_forget(device);
   pipe->delete_rasterizer_state(pipe, cso);
}

static void *
rast_state_for_draw(struct rwa_render *render, const struct rwa_draw *draw,
                    bool clip_enabled, char *why, size_t why_size)
{
   struct rwa_device *device = render->device;

   unsigned cull_face;
   switch (draw->cull_mode) {
   case 0: cull_face = PIPE_FACE_NONE;  break;   /* MTLCullModeNone */
   case 1: cull_face = PIPE_FACE_FRONT; break;   /* MTLCullModeFront */
   case 2: cull_face = PIPE_FACE_BACK;  break;   /* MTLCullModeBack */
   default:
      say(why, why_size, "cull_mode %u is not a Metal MTLCullMode", draw->cull_mode);
      return NULL;
   }

   unsigned front_ccw;
   switch (draw->front_facing_winding) {
   case 0: front_ccw = 0; break;   /* MTLWindingClockwise */
   case 1: front_ccw = 1; break;   /* MTLWindingCounterClockwise */
   default:
      say(why, why_size, "front_facing_winding %u is not a Metal MTLWinding",
          draw->front_facing_winding);
      return NULL;
   }

   unsigned fill_mode;
   switch (draw->triangle_fill_mode) {
   case 0: fill_mode = PIPE_POLYGON_MODE_FILL; break;   /* MTLTriangleFillModeFill */
   case 1: fill_mode = PIPE_POLYGON_MODE_LINE; break;   /* MTLTriangleFillModeLines */
   default:
      say(why, why_size, "triangle_fill_mode %u is not a Metal MTLTriangleFillMode",
          draw->triangle_fill_mode);
      return NULL;
   }

   uint32_t bias_bits, slope_bits, clamp_bits;
   float bias = rast_norm_float(draw->depth_bias, &bias_bits);
   float slope = rast_norm_float(draw->depth_bias_slope_scale, &slope_bits);
   bool offset_en = (bias != 0.0f || slope != 0.0f);
   float clamp = offset_en ? rast_norm_float(draw->depth_bias_clamp, &clamp_bits)
                           : rast_norm_float(0.0f, &clamp_bits);

   unsigned pass_gl = draw->pass_opengl_mode_enabled ? 1u : 0u;
   unsigned provoking_last = draw->provoking_vertex_mode == 1 ? 1u : 0u;
   unsigned scissor = clip_enabled ? 1u : 0u;

   uint32_t flags = pass_gl | (provoking_last << 1) | (scissor << 2) |
                    (draw->cull_mode << 3) | (front_ccw << 5) |
                    (draw->triangle_fill_mode << 6) | ((offset_en ? 1u : 0u) << 7);

   unsigned oldest = 0, empty = RWA_RAST_STATE_CACHE;
   for (unsigned i = 0; i < RWA_RAST_STATE_CACHE; i++) {
      struct rwa_rast_state_entry *e = &render->rast_states[i];
      if (!e->cso) {
         if (empty == RWA_RAST_STATE_CACHE)
            empty = i;
         continue;
      }
      if (e->flags == flags && e->bias_bits == bias_bits &&
          e->slope_bits == slope_bits && e->clamp_bits == clamp_bits) {
         e->tick = ++render->rast_tick;
         return e->cso;
      }
      if (e->tick < render->rast_states[oldest].tick)
         oldest = i;
   }

   unsigned slot = empty != RWA_RAST_STATE_CACHE ? empty : oldest;
   struct rwa_rast_state_entry *e = &render->rast_states[slot];
   if (e->cso) {
      rast_delete_cso(device, e->cso);
      e->cso = NULL;
   }

   struct pipe_rasterizer_state rast_state = {
      .cull_face = cull_face,
      .front_ccw = front_ccw,
      .fill_front = fill_mode,
      .fill_back = fill_mode,
      .offset_tri = offset_en ? 1 : 0,
      .offset_line = offset_en ? 1 : 0,
      .offset_units_unscaled = 0,
      .offset_units = bias,
      .offset_scale = slope,
      .offset_clamp = clamp,
      .half_pixel_center = 1,
      .bottom_edge_rule = 1,
      .depth_clip_near = 1,
      .depth_clip_far = 1,
      .clip_halfz = pass_gl ? 0 : 1,
      .clip_plane_enable = render->rast_clip_planes,
      .point_smooth = render->shape.point_smooth_enabled ? 1 : 0,
      .rasterizer_discard = render->shape.rasterization_disabled ? 1 : 0,
      .multisample = render->rast_multisample ? 1 : 0,
      .line_width = 1.0f,
      .flatshade_first = provoking_last ? 0 : 1,
      .scissor = scissor ? 1 : 0,
   };
   void *cso = device->pipe->create_rasterizer_state(device->pipe, &rast_state);
   if (!cso) {
      say(why, why_size, "%s would not make the rasterizer state", rwa_device_name(device));
      return NULL;
   }
   *e = (struct rwa_rast_state_entry){
      .tick = ++render->rast_tick,
      .flags = flags,
      .bias_bits = bias_bits,
      .slope_bits = slope_bits,
      .clamp_bits = clamp_bits,
      .cso = cso,
   };
   return cso;
}
