#include "engine/render/ray_reconstruction.hpp"

#include <volk.h>

// NGX's headers build on one another: its own order, kept from the formatter's
// clang-format off
#define NGX_ENABLE_DEPRECATED_GET_PARAMETERS 1
#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#include <nvsdk_ngx_defs_dlssd.h>
#include <nvsdk_ngx_helpers_dlssd.h>
// clang-format on

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <filesystem>
#include <format>
#include <system_error>

namespace fv::render {

namespace {
// NGX's application identifier: the SDK's placeholder, as the old renderer passes it. A release
// should carry one NVIDIA gives the application.
constexpr uint64_t kApplicationId = 0x12345678ABCDEF01ULL;
// How the extension queries name the application (the old renderer's ApplicationInfo): NGX makes no
// API context for an engine type of its own, so the old wrapper names Omniverse's
constexpr NVSDK_NGX_EngineType kEngineType    = NVSDK_NGX_ENGINE_TYPE_OMNIVERSE;
constexpr const char*          kEngineVersion = "0.0";
constexpr const char*          kProjectId     = "nvpro-samples";
// Where NGX keeps its logs and data: a folder of the user's temporary files
constexpr const char* kDataFolder = "figure_viewer_ngx";
// The device extensions NGX's query (NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements) names for
// Ray Reconstruction in SDK 310.9.16, named here instead of asked: the query takes 1.2 s, before the
// window can show. Check them against it when DLSS_VERSION changes.
constexpr std::array<const char*, 4> kDeviceExtensions = {VK_NVX_BINARY_IMPORT_EXTENSION_NAME, VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME,
                                                          VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
                                                          VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
// The mode the input size is asked at, and the network made at: about two thirds across, the old
// renderer's default (dlssRrQuality), where the smaller trace more than pays for the network
constexpr NVSDK_NGX_PerfQuality_Value kQuality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
// One GPU: the network is made on, and seen by, its only node
constexpr uint32_t kNodeMask = 0x1;

// What NGX says of a result, in UTF-8
std::string describe(NVSDK_NGX_Result result) {
  const std::string text = std::filesystem::path(GetNGXResultAsString(result)).string();
  return text.empty() ? std::format("NGX result {:#x}", uint32_t(result)) : text;
}

std::filesystem::path dataPath() {
  std::error_code       error;
  std::filesystem::path path = std::filesystem::temp_directory_path(error) / kDataFolder;
  std::filesystem::create_directories(path, error);
  return path;
}

// A query of what NGX needs for Ray Reconstruction, naming the application by its project
struct Discovery {
  std::wstring                   path = dataPath().wstring();
  NVSDK_NGX_FeatureCommonInfo    common{};
  NVSDK_NGX_FeatureDiscoveryInfo info{};

  Discovery() {
    info.SDKVersion                             = NVSDK_NGX_Version_API;
    info.FeatureID                              = NVSDK_NGX_Feature_RayReconstruction;
    info.Identifier.IdentifierType              = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    info.Identifier.v.ProjectDesc.EngineType    = kEngineType;
    info.Identifier.v.ProjectDesc.EngineVersion = kEngineVersion;
    info.Identifier.v.ProjectDesc.ProjectId     = kProjectId;
    info.ApplicationDataPath                    = path.c_str();
    info.FeatureInfo                            = &common;
  }
};

std::vector<std::string> namesOf(const VkExtensionProperties* properties, uint32_t count) {
  std::vector<std::string> names;
  for(uint32_t i = 0; i < count; ++i)
    names.emplace_back(properties[i].extensionName);
  return names;
}

NVSDK_NGX_Resource_VK resourceOf(const RayReconstruction::Image& image, VkExtent2D size, bool written) {
  return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
                                                image.format, size.width, size.height, written);
}
}  // namespace

struct RayReconstruction::Impl {
  VkDevice             device     = VK_NULL_HANDLE;
  NVSDK_NGX_Parameter* parameters = nullptr;
  bool                 available  = false;
  NVSDK_NGX_Handle*    handle     = nullptr;
  VkExtent2D           input{};
  VkExtent2D           output{};

  void release() {
    if(handle)
      NVSDK_NGX_VULKAN_ReleaseFeature(handle);
    handle = nullptr;
    input  = {};
    output = {};
  }
};

RayReconstruction::RayReconstruction()
    : m_impl(std::make_unique<Impl>()) {}

RayReconstruction::~RayReconstruction() {
  deinit();
}

std::vector<std::string> RayReconstruction::instanceExtensions() {
  Discovery              discovery;
  uint32_t               count      = 0;
  VkExtensionProperties* properties = nullptr;
  if(NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&discovery.info, &count, &properties)))
    return {};
  return namesOf(properties, count);
}

std::span<const char* const> RayReconstruction::deviceExtensions() {
  return kDeviceExtensions;
}

std::string RayReconstruction::init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device) {
  deinit();
  const std::wstring          path = dataPath().wstring();
  NVSDK_NGX_FeatureCommonInfo common{};
  common.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
  if(const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init(kApplicationId, path.c_str(), instance, gpu, device,
                                                      vkGetInstanceProcAddr, vkGetDeviceProcAddr, &common);
     NVSDK_NGX_FAILED(r))
    return std::format("NGX could not start ({})", describe(r));
  m_impl->device = device;
  if(const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&m_impl->parameters);
     NVSDK_NGX_FAILED(r) || !m_impl->parameters)
    return std::format("NGX gave no capabilities ({})", describe(r));

  // the driver, the GPU and the application each may say no (the old wrapper's querySupport)
  int32_t  needsDriver = 0, supported = 0, initialised = 0;
  uint32_t major = 0, minor = 0;
  if(NVSDK_NGX_SUCCEED(m_impl->parameters->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &needsDriver))
     && needsDriver) {
    m_impl->parameters->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMajor, &major);
    m_impl->parameters->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMinor, &minor);
    return std::format("it needs a driver of version {}.{} or later", major, minor);
  }
  if(NVSDK_NGX_FAILED(m_impl->parameters->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &supported)) || !supported)
    return "this GPU doesn't run it";
  if(NVSDK_NGX_FAILED(m_impl->parameters->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &initialised)) || !initialised)
    return "NGX refused it for this application";
  m_impl->available = true;
  return {};
}

void RayReconstruction::deinit() {
  if(!m_impl->device)
    return;
  m_impl->release();
  if(m_impl->parameters)
    NVSDK_NGX_VULKAN_DestroyParameters(m_impl->parameters);
  NVSDK_NGX_VULKAN_Shutdown1(m_impl->device);
  *m_impl = {};
}

bool RayReconstruction::available() const {
  return m_impl->available;
}

VkExtent2D RayReconstruction::inputSize(VkExtent2D output) const {
  if(!m_impl->available)
    return {};
  VkExtent2D optimal{}, largest{}, smallest{};
  float      sharpness = 0.0f;  // not one of Ray Reconstruction's
  if(NVSDK_NGX_FAILED(NGX_DLSSD_GET_OPTIMAL_SETTINGS(m_impl->parameters, output.width, output.height, kQuality,
                                                     &optimal.width, &optimal.height, &largest.width, &largest.height,
                                                     &smallest.width, &smallest.height, &sharpness))
     || optimal.width == 0 || optimal.height == 0)
    return {};
  return optimal;
}

void RayReconstruction::release() {
  m_impl->release();
}

std::string RayReconstruction::create(VkCommandBuffer cmd, VkExtent2D input, VkExtent2D output) {
  m_impl->release();
  if(!m_impl->available)
    return "Ray Reconstruction isn't available";
  NVSDK_NGX_DLSSD_Create_Params params{};
  params.InDenoiseMode   = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
  params.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;  // in the normal's w
  params.InUseHWDepth    = NVSDK_NGX_DLSS_Depth_Type_HW;          // z / w, through viewToClip
  params.InWidth         = input.width;
  params.InHeight        = input.height;
  params.InTargetWidth   = output.width;
  params.InTargetHeight  = output.height;
  // left at 0 it is MaxPerf, which won't upscale an input sized for MaxQuality (the old wrapper's note)
  params.InPerfQualityValue = kQuality;
  // "optional", but needed: light past 1, and motion at the input's size
  params.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
  if(const NVSDK_NGX_Result r =
         NGX_VULKAN_CREATE_DLSSD_EXT1(m_impl->device, cmd, kNodeMask, kNodeMask, &m_impl->handle, m_impl->parameters, &params);
     NVSDK_NGX_FAILED(r)) {
    m_impl->handle = nullptr;
    return std::format("the network for {} x {} to {} x {} could not be made ({})", input.width, input.height,
                       output.width, output.height, describe(r));
  }
  m_impl->input  = input;
  m_impl->output = output;
  return {};
}

VkExtent2D RayReconstruction::createdInput() const {
  return m_impl->input;
}

VkExtent2D RayReconstruction::createdOutput() const {
  return m_impl->output;
}

std::string RayReconstruction::evaluate(VkCommandBuffer cmd, const Images& images, const Frame& frame) {
  if(!m_impl->handle)
    return "no network has been made";
  const VkExtent2D in = m_impl->input, out = m_impl->output;
  NVSDK_NGX_Resource_VK color = resourceOf(images.color, in, false), diffuse = resourceOf(images.diffuseAlbedo, in, false),
                        specular = resourceOf(images.specularAlbedo, in, false),
                        normals = resourceOf(images.normalRoughness, in, false), motion = resourceOf(images.motion, in, false),
                        depth = resourceOf(images.depth, in, false), output = resourceOf(images.output, out, true);

  NVSDK_NGX_VK_DLSSD_Eval_Params params{};
  params.pInColor          = &color;
  params.pInOutput         = &output;
  params.pInDiffuseAlbedo  = &diffuse;
  params.pInSpecularAlbedo = &specular;
  params.pInNormals        = &normals;
  params.pInRoughness      = &normals;  // packed: NGX still wants it set, to the normals (the old wrapper's note)
  params.pInDepth          = &depth;
  params.pInMotionVectors  = &motion;
  // NGX wants the offset that takes the jitter back out
  params.InJitterOffsetX                  = -frame.jitter.x;
  params.InJitterOffsetY                  = -frame.jitter.y;
  params.InMVScaleX                       = 1.0f;  // the motion is in pixels
  params.InMVScaleY                       = 1.0f;
  params.InRenderSubrectDimensions.Width  = in.width;
  params.InRenderSubrectDimensions.Height = in.height;
  // glm's matrices are column-major, NGX's row-major
  glm::mat4 worldToView       = glm::transpose(frame.worldToView);
  glm::mat4 viewToClip        = glm::transpose(frame.viewToClip);
  params.pInWorldToViewMatrix = glm::value_ptr(worldToView);
  params.pInViewToClipMatrix  = glm::value_ptr(viewToClip);
  params.InReset              = frame.reset ? 1 : 0;
  if(const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd, m_impl->handle, m_impl->parameters, &params); NVSDK_NGX_FAILED(r))
    return std::format("the evaluation failed ({})", describe(r));
  return {};
}

}  // namespace fv::render
