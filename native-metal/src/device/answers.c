/* SPDX-License-Identifier: MIT */
/* What the device answers about itself: its limits, features and families. */
#include "device/device.h"
#include "texture/texture.h"
#include "mmt_tables.h"

uint64_t
mmd_device_max_buffer_length(const NmbDevice *d)
{
   (void)d;
   return 256ull << 20; /* what one GPU address range below 4 GB gives a buffer here */
}

uint64_t
mmd_device_linear_bytes_per_row(const NmbDevice *d, uint64_t format, uint64_t width)
{
   (void)d;
   const uint32_t bpp = mo_bytes_per_pixel(format);
   if (!bpp || width == 0 || width > 8192) {
      MMD_REFUSE("mali-metal: not supported: linear rows of format %llu", (unsigned long long)format);
      return 0;
   }
   return (width * bpp + 63) & ~63ull; /* Bifrost's linear row alignment */
}

/* What this driver can say about itself, by Metal selector (nmb_device_answer_selector / nmb_device_answer). The
 * frontend installs every selector listed here as a method of its device class at device open, so a refusal here
 * is a refusal of every process at its first frame: the list is the bridge's (Apple's private counts and flags the
 * frontend asks for, and the public queries), and each value is what mali-metal on this G72 does -- not what an
 * Apple GPU does, and not what metal2vulkan answers where the two differ. Where the answer is about the frontend
 * rather than the back end (the frontend implements it the same way over either), it is the frontend's. */
enum { MO_COUNT = 0, MO_FLAG = 1, MO_COUNT_ARG = 2, MO_FLAG_ARG = 3 };

static const struct {
   const char *selector;
   uint32_t kind;
   uint64_t value;
} mo_answers[] = {
   /* Apple's private counts */
   {"gpuCoreCount", MO_COUNT, 18}, /* MP18 */
   {"maxVertexAmplificationCount", MO_COUNT, 1},
   {"deviceLinearTextureAlignmentBytes", MO_COUNT, MO_LINEAR_ALIGN},
   {"linearTextureAlignmentBytes", MO_COUNT, MO_LINEAR_ALIGN},
   {"iosurfaceTextureAlignmentBytes", MO_COUNT, MO_LINEAR_ALIGN},
   {"iosurfaceReadOnlyTextureAlignmentBytes", MO_COUNT, MO_LINEAR_ALIGN},
   {"maxVertexBuffers", MO_COUNT, MM_MAX_BUFFERS},
   {"maxFragmentBuffers", MO_COUNT, MM_MAX_BUFFERS},
   {"maxComputeBuffers", MO_COUNT, MM_MAX_BUFFERS},
   {"maxTileBuffers", MO_COUNT, 0}, /* no tile shaders */
   {"maxVertexTextures", MO_COUNT, MM_MAX_TEXTURES},
   {"maxFragmentTextures", MO_COUNT, MM_MAX_TEXTURES},
   {"maxComputeTextures", MO_COUNT, MM_MAX_TEXTURES},
   {"maxTileTextures", MO_COUNT, 0},
   {"maxVertexSamplers", MO_COUNT, MM_MAX_TEXTURES},
   {"maxFragmentSamplers", MO_COUNT, MM_MAX_TEXTURES},
   {"maxComputeSamplers", MO_COUNT, MM_MAX_TEXTURES},
   {"maxTileSamplers", MO_COUNT, 0},
   {"maxComputeThreadgroupMemory", MO_COUNT, 32768}, /* Bifrost's shared memory, as PanVK's maxComputeSharedMemorySize */
   {"maxComputeThreadgroupMemoryAlignmentBytes", MO_COUNT, 16},
   {"maxRasterizationRateLayerCount", MO_COUNT, 0},
   {"maxTextureWidth2D", MO_COUNT, MO_MAX_TEXTURE_SIDE},
   {"maxTextureHeight2D", MO_COUNT, MO_MAX_TEXTURE_SIDE},
   {"maxTextureLayers", MO_COUNT, 1}, /* 2D textures of one slice */
   {"maxTotalComputeThreadsPerThreadgroup", MO_COUNT, MO_THREADS_PER_GROUP},
   {"maxViewportCount", MO_COUNT, 1},
   /* Apple's private flags */
   {"isFramebufferReadSupported", MO_FLAG, 1}, /* [[color(n)]]: Bifrost's tile reads */
   {"isLargeMRTSupported", MO_FLAG, 0},
   {"isRGB10A2GammaSupported", MO_FLAG, 0},
   {"supportsBufferWithAddressRanges", MO_FLAG, 0},
   {"supportsBufferWithIOSurface", MO_FLAG, 0},
   {"supportsCommandBufferJump", MO_FLAG, 0},
   {"supportsComputeCompressedTextureWrite", MO_FLAG, 0},
   {"supportsConditionalLoadStore", MO_FLAG, 0},
   {"supportsDynamicAttributeStride", MO_FLAG, 0},
   {"supportsExtendedXR10Formats", MO_FLAG, 0},
   {"supportsFloat16BCubicFiltering", MO_FLAG, 0},
   {"supportsHeapWithAddressRanges", MO_FLAG, 0},
   {"supportsImageBlocks", MO_FLAG, 0},
   {"supportsMemoryOrderAtomics", MO_FLAG, 0},
   {"supportsNativeHardwareFP16", MO_FLAG, 1}, /* Bifrost's 16-bit ALU, which the compiler uses for half */
   {"supportsNonSquareTileShaders", MO_FLAG, 0},
   {"supportsProgrammableSamplePositions", MO_FLAG, 0},
   {"supportsResourceDetachBacking", MO_FLAG, 0},
   {"supportsSharedTextureHandles", MO_FLAG, 0},
   {"supportsSIMDReduction", MO_FLAG, 0},
   {"supportsSIMDShuffleAndFill", MO_FLAG, 0},
   {"supportsTexture2DMultisampleArray", MO_FLAG, 0},
   {"supportsTileShaders", MO_FLAG, 0},
   /* the public queries */
   {"maxThreadgroupMemoryLength", MO_COUNT, 32768},
   {"argumentBuffersSupport", MO_COUNT, 0}, /* MTLArgumentBuffersTier1 */
   {"readWriteTextureSupport", MO_COUNT, 0}, /* MTLReadWriteTextureTierNone */
   {"maxColorAttachments", MO_COUNT, MM_MAX_COLORS},
   {"minConstantBufferAlignmentBytes", MO_COUNT, 4}, /* any offset: a misaligned one is copied into the pass */
   {"deviceLinearReadOnlyTextureAlignmentBytes", MO_COUNT, MO_LINEAR_ALIGN},
   {"areRasterOrderGroupsSupported", MO_FLAG, 0},
   {"supportsRasterOrderGroups", MO_FLAG, 0},
   {"isDepth24Stencil8PixelFormatSupported", MO_FLAG, 0},
   {"areProgrammableSamplePositionsSupported", MO_FLAG, 0},
   {"supports32BitFloatFiltering", MO_FLAG, 0},
   {"supportsMemorylessRenderTargets", MO_FLAG, 1},
   {"supportsSamplerReductionMode", MO_FLAG, 0},
   {"supportsYCBCRFormats12", MO_FLAG, 0},
   {"supportsYCBCRPackedFormats12", MO_FLAG, 0},
   {"supportsSIMDGroup", MO_FLAG, 0},
   {"minimumLinearTextureAlignmentForPixelFormat:", MO_COUNT_ARG, 0},
   {"supportsTextureSampleCount:", MO_FLAG_ARG, 0},
   {"supportsVertexAmplificationCount:", MO_FLAG_ARG, 0},
   {"supportsRasterizationRateMapWithLayerCount:", MO_FLAG_ARG, 0},
   {"supportsFamily:", MO_FLAG_ARG, 0},
   {"supportsPrimitiveType:", MO_FLAG_ARG, 0},
   {"supportsTextureWriteRoundingMode:", MO_FLAG_ARG, 0},
};

/* The GPU families supportsFamily: answers true: the target hardware's (iPad7,1's Apple3 and the families below it),
 * as over the bridge. The OS was built against them and takes its only working path through them (Core Image's
 * Metal context needs Apple2; QuartzCore splits a frame into command buffers of 128 draws where Apple3 is false).
 * Each row of those families this driver does not meet stays a refusal by name where it is used, and
 * nmb_device_family_waivers lists them. */
static const struct {
   int64_t raw;
   const char *name;
} mo_families[] = {
   {1001, "Apple1"}, {1002, "Apple2"}, {1003, "Apple3"}, {3001, "Common1"}, {3002, "Common2"},
};
#define MO_WAIVED_DEPTH "depth and stencil attachments; "
#define MO_WAIVED_DEPTH_ON \
   "depth clamp and a function-less depth pipeline (MM_DEPTH=1: Depth16Unorm, Depth32Float, Stencil8 and " \
   "Depth32Float_Stencil8 attachments are on); "
static const char mo_waived_rest[] =
   "MSAA targets and resolve; texture arrays and cube textures (3D: sampled and blitted, "
   "not rendered into); compressed formats (PVRTC, ETC2, ASTC); kernel texture writes, SIMD-group functions; occlusion "
   "queries; visibility results; YCbCr planes";

const char *
mmd_device_answer_selector(size_t index, uint32_t *kind)
{
   if (index >= sizeof(mo_answers) / sizeof(mo_answers[0]))
      return NULL;
   if (kind)
      *kind = mo_answers[index].kind;
   return mo_answers[index].selector;
}

bool
mmd_device_answer(const NmbDevice *d, const char *selector, uint64_t arg, uint64_t *out)
{
   (void)d;
   if (!selector || !out) {
      MMD_REFUSE("mali-metal: a device query without a selector or an answer");
      return false;
   }
   unsigned i = 0;
   const unsigned n = sizeof(mo_answers) / sizeof(mo_answers[0]);
   while (i < n && strcmp(mo_answers[i].selector, selector) != 0)
      i++;
   if (i == n) {
      /* not "not supported": the frontend asks only what the list above names; anything else is its mistake */
      MMD_REFUSE("mali-metal: %s is not a device query of mali-metal", selector);
      return false;
   }
   uint64_t v = mo_answers[i].value;
   if (!strcmp(selector, "minimumLinearTextureAlignmentForPixelFormat:")) {
      if (!mo_bytes_per_pixel(arg)) {
         MMD_REFUSE("mali-metal: no linear texture of pixel format %llu", (unsigned long long)arg);
         return false;
      }
      v = MO_LINEAR_ALIGN;
   } else if (!strcmp(selector, "supportsTextureSampleCount:")) {
      /* MM_MSAA=1 draws 4 samples a pixel (encoder.c); without this answer no client asks for them, and the frontend's
       * SWEET_MTL2_MSAA2 (2 made with 4, MercuryPosterExtension's poster) cannot see 4 here */
      v = arg == 1 || (arg == 4 && mm_switch_msaa());
   } else if (!strcmp(selector, "supportsVertexAmplificationCount:")) {
      v = arg == 1;
   } else if (!strcmp(selector, "supportsRasterizationRateMapWithLayerCount:")) {
      v = 0;
   } else if (!strcmp(selector, "supportsFamily:")) {
      v = 0;
      for (unsigned f = 0; f < sizeof(mo_families) / sizeof(mo_families[0]); f++)
         v |= mo_families[f].raw == (int64_t)arg;
   } else if (!strcmp(selector, "supportsPrimitiveType:")) {
      uint32_t mode;
      v = arg <= UINT32_MAX && mmt_draw_mode((uint32_t)arg, &mode); /* points, lines, strips, triangles */
   } else if (!strcmp(selector, "supportsTextureWriteRoundingMode:")) {
      v = arg == 0; /* MTLTextureWriteRoundingModeNative */
   }
   *out = v;
   return true;
}

size_t
mmd_device_vendor_name(const NmbDevice *d, char *out, size_t size)
{
   (void)d;
   static const char name[] = "ARM";
   if (out && size) {
      strncpy(out, name, size - 1);
      out[size - 1] = 0;
   }
   return sizeof(name) - 1;
}

/* The rows of the target families (mo_families) this driver does not meet, one family per line. */
size_t
mmd_device_family_waivers(const NmbDevice *d, char *out, size_t size)
{
   (void)d;
   char text[2048];
   size_t len = 0;
   for (unsigned f = 0; f < sizeof(mo_families) / sizeof(mo_families[0]) && len < sizeof(text); f++)
      len += (size_t)snprintf(text + len, sizeof(text) - len, "%s: %s%s\n", mo_families[f].name,
                              mm_switch_depth() ? MO_WAIVED_DEPTH_ON : MO_WAIVED_DEPTH, mo_waived_rest);
   if (len >= sizeof(text))
      len = sizeof(text) - 1;
   if (out && size) {
      const size_t k = len < size - 1 ? len : size - 1;
      memcpy(out, text, k);
      out[k] = 0;
   }
   return len;
}

bool
mmd_device_max_threads_per_threadgroup(const NmbDevice *d, uint64_t out[3])
{
   (void)d;
   if (!out) {
      MMD_REFUSE("mali-metal: maxThreadsPerThreadgroup without an answer");
      return false;
   }
   out[0] = out[1] = out[2] = MO_THREADS_PER_GROUP;
   return true;
}
