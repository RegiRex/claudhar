// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// claudhar-pipeline-cost: creates graphics pipelines from SPIR-V files on the
// device it runs on and prints what the GPU driver reports for each one: the
// driver memory it holds for the pipeline (VK_EXT_device_memory_report), how
// long creation took, and the statistics of each compiled stage
// (VK_KHR_pipeline_executable_properties; on Qualcomm's driver these include
// the scratch memory and the register footprint per shader instance). It exists
// because Qualcomm's driver held 24 MiB for every fragment-ubershader pipeline
// and about 50 MiB for each of one game's pipelines (0.0.11-alpha on the AYN
// Thor), and what in a shader costs that can only be found by compiling
// variants on that driver. It needs neither the emulator nor a game: push it
// with a manifest and SPIR-V files and run it from adb shell.
//
// It mirrors what the emulator's renderer asks of the driver wherever that can
// change a compile: the device features, the three descriptor set layouts, one
// color and one depth attachment and the dynamic states
// (video_core/renderer_vulkan/vk_instance.cpp, vk_pipeline_cache.cpp and
// vk_graphics_pipeline.cpp). Those are kept in step by hand.
//
// Manifest: one pipeline per line; "#" starts a comment; paths are relative to
// the manifest.
//   <name> vs=<file.spv> [gs=<file.spv>] fs=<file.spv> [blend=0|1] [logic=0|1]
//          [attr=<location>:<type><components>:<binding>:<offset>]...
//          [bind=<binding>:<stride>:<0 per vertex, 1 per instance>]...
// An attribute's type is the 3DS one, b, u, s or f (signed byte, unsigned byte,
// signed short, float), with 1 to 4 components, as in attr=0:f3:0:0; its Vulkan
// format is chosen on the device as the emulator chooses it. Without attr= the
// vertex inputs are read from the vertex shader and given 16-byte attributes in
// one binding. extract_cache.py writes a manifest from a game's shader cache.
//
// Options:
//   --repeat N   create each pipeline N times and keep them, to see what each
//   further one costs
//   --keep       destroy nothing before the end, and print the total held then
//   --no-stats   do not ask for statistics, to see whether asking changes the
//   memory
//   --no-robust  leave robustBufferAccess off (the emulator turns it on where
//   supported)
//   --eds        use extended dynamic state, as the emulator does except on
//   Qualcomm and ARM
//   --ir DIR     write the driver's internal representations to DIR, if it
//   offers any
//   --events     print every memory event of each pipeline
//
// Output: tab-separated lines that start with "device", "pipe", "stat", "event"
// or "total". Everything runs on the calling thread; the driver may report
// memory from its own threads, so the event list has a lock.

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace {

/// One report from the driver about its own memory.
struct MemoryEvent {
  VkDeviceMemoryReportEventTypeEXT type;
  VkObjectType object_type;
  uint64_t object; ///< The handle the driver names as the owner; may be 0.
  uint64_t id;     ///< The driver's name for the block of memory.
  uint64_t size;
  bool other_thread; ///< Reported from a thread other than the main one.
};

std::mutex memory_mutex;
std::vector<MemoryEvent>
    memory_events; ///< Every report so far, in order; under memory_mutex.
std::thread::id main_thread;

/// The driver's memory callback: appends the report. Called by the driver on
/// any thread, possibly inside a Vulkan call of the main thread; takes only
/// memory_mutex.
VKAPI_ATTR void VKAPI_CALL
OnMemory(const VkDeviceMemoryReportCallbackDataEXT *data, void *) {
  std::scoped_lock lock{memory_mutex};
  memory_events.push_back({data->type, data->objectType, data->objectHandle,
                           data->memoryObjectId, data->size,
                           std::this_thread::get_id() != main_thread});
}

/// How many reports there are; a position to measure from. Main thread.
size_t MemoryMark() {
  std::scoped_lock lock{memory_mutex};
  return memory_events.size();
}

/// What the reports in [from, to) left allocated, in bytes.
struct Held {
  uint64_t pipeline =
      0;               ///< Blocks the driver typed as belonging to a pipeline.
  uint64_t other = 0;  ///< Blocks of any other type.
  uint64_t handle = 0; ///< Of all blocks, those whose owner is `owner`.
  uint32_t events = 0;
  uint32_t other_threads =
      0; ///< Reports that came from a thread other than the main one.
  uint32_t failed = 0;
};

/// Sums the blocks allocated and not freed again by the reports in [from, to).
/// `owner` is the handle to compare the driver's owner with. Main thread;
/// copies under the lock.
Held HeldBetween(size_t from, size_t to, uint64_t owner) {
  std::vector<MemoryEvent> events;
  {
    std::scoped_lock lock{memory_mutex};
    events.assign(memory_events.begin() + from, memory_events.begin() + to);
  }
  Held held;
  std::unordered_map<uint64_t, MemoryEvent> blocks;
  for (const MemoryEvent &event : events) {
    ++held.events;
    held.other_threads += event.other_thread;
    switch (event.type) {
    case VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATE_EXT:
    case VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_IMPORT_EXT:
      blocks.emplace(event.id, event);
      break;
    case VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT:
    case VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_UNIMPORT_EXT:
      blocks.erase(event.id); // A block from before `from` is not this span's.
      break;
    default:
      ++held.failed;
      break;
    }
  }
  for (const auto &[id, block] : blocks) {
    (block.object_type == VK_OBJECT_TYPE_PIPELINE ? held.pipeline
                                                  : held.other) += block.size;
    held.handle += block.object == owner ? block.size : 0;
  }
  return held;
}

/// The bytes that the reports in [from, to) freed of blocks allocated before
/// `from`.
uint64_t FreedBetween(size_t from, size_t to) {
  std::scoped_lock lock{memory_mutex};
  std::unordered_map<uint64_t, uint64_t> earlier;
  for (size_t i = 0; i < from; ++i) {
    const MemoryEvent &event = memory_events[i];
    if (event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATE_EXT ||
        event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_IMPORT_EXT) {
      earlier[event.id] = event.size;
    } else if (event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT ||
               event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_UNIMPORT_EXT) {
      earlier.erase(event.id);
    }
  }
  uint64_t freed = 0;
  for (size_t i = from; i < to; ++i) {
    const MemoryEvent &event = memory_events[i];
    const auto it = earlier.find(event.id);
    if (it != earlier.end() &&
        (event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT ||
         event.type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_UNIMPORT_EXT)) {
      freed += it->second;
      earlier.erase(it);
    }
  }
  return freed;
}

/// Ends the program with a message; nothing here can go on after a failed setup
/// call.
[[noreturn]] void Fail(const char *what, long code = 0) {
  std::fprintf(stderr, "error: %s (%ld)\n", what, code);
  std::exit(1);
}

/// Reads a SPIR-V file; empty when it is missing or not SPIR-V.
std::vector<uint32_t> ReadSpirv(const std::string &path) {
  std::ifstream file{path, std::ios::binary | std::ios::ate};
  if (!file) {
    return {};
  }
  const std::streamsize size = file.tellg();
  std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
  file.seekg(0);
  file.read(reinterpret_cast<char *>(words.data()),
            static_cast<std::streamsize>(words.size() * 4));
  if (words.size() < 5 || words[0] != 0x07230203) {
    return {};
  }
  return words;
}

/// A vertex shader input found in its SPIR-V.
struct ShaderInput {
  uint32_t location;
  VkFormat format; ///< Four 32-bit components of the input's base type.
};

/// Reads the vertex shader's inputs that have a location, so that a pipeline
/// can be given matching attributes. Understands only what glslang writes for
/// float and integer vectors.
std::vector<ShaderInput> VertexInputs(const std::vector<uint32_t> &spirv) {
  std::unordered_map<uint32_t, uint32_t> locations, pointee, element;
  std::unordered_map<uint32_t, VkFormat> base;
  std::vector<std::pair<uint32_t, uint32_t>> variables; // id, pointer type
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t op = spirv[i] & 0xFFFF, count = spirv[i] >> 16;
    if (count == 0 || i + count > spirv.size()) {
      break;
    }
    const uint32_t *w = &spirv[i];
    if (op == 71 && count >= 4 && w[2] == 30) { // OpDecorate Location
      locations[w[1]] = w[3];
    } else if (op == 22) { // OpTypeFloat
      base[w[1]] = VK_FORMAT_R32G32B32A32_SFLOAT;
    } else if (op == 21) { // OpTypeInt
      base[w[1]] =
          w[3] ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT;
    } else if (op == 23) { // OpTypeVector
      element[w[1]] = w[2];
    } else if (op == 32) { // OpTypePointer
      pointee[w[1]] = w[3];
    } else if (op == 59 && w[3] == 1) { // OpVariable, storage class Input
      variables.emplace_back(w[2], w[1]);
    }
    i += count;
  }
  std::vector<ShaderInput> inputs;
  for (const auto &[id, pointer] : variables) {
    const auto location = locations.find(id);
    if (location == locations.end()) {
      continue; // A built-in.
    }
    uint32_t type = pointee[pointer];
    if (const auto vector = element.find(type); vector != element.end()) {
      type = vector->second;
    }
    const auto format = base.find(type);
    inputs.push_back({location->second, format != base.end()
                                            ? format->second
                                            : VK_FORMAT_R32G32B32A32_SFLOAT});
  }
  std::sort(inputs.begin(), inputs.end(),
            [](const ShaderInput &a, const ShaderInput &b) {
              return a.location < b.location;
            });
  return inputs;
}

/// A vertex attribute as the emulator's pipeline cache records it.
struct PicaAttribute {
  uint32_t location;
  char type;      ///< 'b', 'u', 's' or 'f': signed byte, unsigned byte, signed
                  ///< short, float.
  uint32_t count; ///< Components, 1 to 4.
  uint32_t binding;
  uint32_t offset;
};

/// One line of the manifest.
struct PipelineSpec {
  std::string name;
  std::string vs, gs, fs;
  bool blend = false;
  bool logic = true;
  std::vector<PicaAttribute> attributes;
  std::vector<VkVertexInputBindingDescription> bindings;
};

/// Reads the manifest; ends the program on a line it cannot read.
std::vector<PipelineSpec> ReadManifest(const std::string &path) {
  std::ifstream file{path};
  if (!file) {
    Fail("cannot open the manifest");
  }
  const std::string folder = path.find('/') == std::string::npos
                                 ? ""
                                 : path.substr(0, path.rfind('/') + 1);
  std::vector<PipelineSpec> specs;
  std::string line;
  while (std::getline(file, line)) {
    if (const size_t comment = line.find('#'); comment != std::string::npos) {
      line.resize(comment);
    }
    std::istringstream words{line};
    PipelineSpec spec;
    if (!(words >> spec.name)) {
      continue;
    }
    std::string word;
    while (words >> word) {
      const size_t equals = word.find('=');
      const std::string key = word.substr(0, equals);
      const std::string value =
          equals == std::string::npos ? "" : word.substr(equals + 1);
      unsigned a = 0, b = 0, c = 0, d = 0;
      char type = 0;
      if (key == "vs") {
        spec.vs = folder + value;
      } else if (key == "gs") {
        spec.gs = folder + value;
      } else if (key == "fs") {
        spec.fs = folder + value;
      } else if (key == "blend") {
        spec.blend = value == "1";
      } else if (key == "logic") {
        spec.logic = value == "1";
      } else if (key == "attr" &&
                 std::sscanf(value.c_str(), "%u:%c%u:%u:%u", &a, &type, &b, &c,
                             &d) == 5 &&
                 std::strchr("busf", type) && b >= 1 && b <= 4) {
        spec.attributes.push_back({a, type, b, c, d});
      } else if (key == "bind" &&
                 std::sscanf(value.c_str(), "%u:%u:%u", &a, &b, &c) == 3) {
        spec.bindings.push_back(
            {a, b,
             c ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
      } else {
        std::fprintf(stderr, "error: manifest: cannot read \"%s\"\n",
                     word.c_str());
        std::exit(1);
      }
    }
    if (spec.vs.empty() || spec.fs.empty()) {
      Fail("manifest: a pipeline needs vs= and fs=");
    }
    specs.push_back(std::move(spec));
  }
  return specs;
}

/// What the command line asked for.
struct Options {
  std::string manifest;
  std::string ir_folder;
  unsigned repeat = 1;
  bool keep = false;
  bool statistics = true;
  bool robust = true;
  bool extended_dynamic_state = false;
  bool events = false;
};

/// The Vulkan objects every pipeline shares, and the extension calls.
struct Context {
  VkInstance instance{};
  VkPhysicalDevice gpu{};
  VkDevice device{};
  VkPipelineLayout layout{};
  VkRenderPass render_pass{};
  bool has_statistics = false;
  bool has_extended_dynamic_state = false;
  bool has_logic_op = false;
  PFN_vkGetPipelineExecutablePropertiesKHR get_executables{};
  PFN_vkGetPipelineExecutableStatisticsKHR get_statistics{};
  PFN_vkGetPipelineExecutableInternalRepresentationsKHR get_representations{};
  std::unordered_map<std::string, VkShaderModule> modules;
  std::unordered_map<std::string, std::vector<ShaderInput>> inputs;
};

/// Whether vertex buffers can hold `format` on this device.
bool IsVertexFormat(const Context &context, VkFormat format) {
  VkFormatProperties properties;
  vkGetPhysicalDeviceFormatProperties(context.gpu, format, &properties);
  return (properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) != 0;
}

/// The Vulkan format the emulator gives an attribute of a 3DS type and
/// component count on this device (Instance::CreateAttribTable and
/// GraphicsPipeline::Build): the scaled format where vertex buffers can hold
/// it, else the integer one, and the four-component format for three components
/// the device has in neither.
VkFormat AttributeFormat(const Context &context, char type, uint32_t count) {
  static constexpr VkFormat scaled[4][4] = {
      {VK_FORMAT_R8_SSCALED, VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8B8_SSCALED,
       VK_FORMAT_R8G8B8A8_SSCALED},
      {VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED,
       VK_FORMAT_R8G8B8A8_USCALED},
      {VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED,
       VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED},
      {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
       VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT},
  };
  static constexpr VkFormat integer[4][4] = {
      {VK_FORMAT_R8_SINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R8G8B8_SINT,
       VK_FORMAT_R8G8B8A8_SINT},
      {VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8B8_UINT,
       VK_FORMAT_R8G8B8A8_UINT},
      {VK_FORMAT_R16_SINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16B16_SINT,
       VK_FORMAT_R16G16B16A16_SINT},
      {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
       VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT},
  };
  const int row = type == 'b' ? 0 : type == 'u' ? 1 : type == 's' ? 2 : 3;
  const auto pick = [&](uint32_t components) {
    const VkFormat format = scaled[row][components - 1];
    return IsVertexFormat(context, format) ? format
                                           : integer[row][components - 1];
  };
  const VkFormat format = pick(count);
  return count == 3 && !IsVertexFormat(context, format) ? pick(4) : format;
}

/// Creates the instance and the device with the features the emulator enables,
/// and prints the "device" line. Main thread, once.
void CreateDevice(Context &context, const Options &options) {
  const VkApplicationInfo application = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "claudhar-pipeline-cost",
      .apiVersion = VK_API_VERSION_1_1, // TargetVulkanApiVersion.
  };
  const VkInstanceCreateInfo instance_info = {
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pApplicationInfo = &application,
  };
  if (const VkResult result =
          vkCreateInstance(&instance_info, nullptr, &context.instance)) {
    Fail("vkCreateInstance", result);
  }
  uint32_t count = 1;
  vkEnumeratePhysicalDevices(context.instance, &count, &context.gpu);
  if (count == 0) {
    Fail("no Vulkan device");
  }

  vkEnumerateDeviceExtensionProperties(context.gpu, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> available(count);
  vkEnumerateDeviceExtensionProperties(context.gpu, nullptr, &count,
                                       available.data());
  std::vector<const char *> extensions;
  const auto enable = [&](const char *name) {
    const bool found =
        std::any_of(available.begin(), available.end(), [&](const auto &e) {
          return std::strcmp(e.extensionName, name) == 0;
        });
    if (found) {
      extensions.push_back(name);
    }
    return found;
  };
  const bool memory_report = enable(VK_EXT_DEVICE_MEMORY_REPORT_EXTENSION_NAME);
  context.has_statistics =
      enable(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
  const bool barycentric =
      enable(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME);
  const bool interlock =
      enable(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);
  const bool cache_control =
      enable(VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME);
  context.has_extended_dynamic_state =
      options.extended_dynamic_state &&
      enable(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
  enable(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
  enable(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
  const bool driver_properties =
      enable(VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME);

  // The features: what the device offers of what the emulator asks for. Each
  // extension's structure is chained only when its extension is enabled.
  VkPhysicalDeviceFeatures2 offered = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  VkPhysicalDeviceDeviceMemoryReportFeaturesEXT memory_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_MEMORY_REPORT_FEATURES_EXT};
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR statistics_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
  VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR barycentric_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR};
  VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
  VkPhysicalDevicePipelineCreationCacheControlFeaturesEXT cache_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES_EXT};
  VkPhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic_feature = {
      .sType =
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT};
  void **next = &offered.pNext;
  const auto chain = [&](bool enabled, auto &feature) {
    if (enabled) {
      *next = &feature;
      next = &feature.pNext;
    }
  };
  chain(memory_report, memory_feature);
  chain(context.has_statistics, statistics_feature);
  chain(barycentric, barycentric_feature);
  chain(interlock, interlock_feature);
  chain(cache_control, cache_feature);
  chain(context.has_extended_dynamic_state, dynamic_feature);
  vkGetPhysicalDeviceFeatures2(context.gpu, &offered);
  const VkPhysicalDeviceFeatures all = offered.features;
  offered.features = {
      .robustBufferAccess = options.robust ? all.robustBufferAccess : VK_FALSE,
      .geometryShader = all.geometryShader,
      .logicOp = all.logicOp,
      .samplerAnisotropy = all.samplerAnisotropy,
      .fragmentStoresAndAtomics = all.fragmentStoresAndAtomics,
      .shaderClipDistance = all.shaderClipDistance,
  };
  context.has_logic_op = all.logicOp;
  context.has_statistics =
      context.has_statistics && statistics_feature.pipelineExecutableInfo;

  const VkDeviceDeviceMemoryReportCreateInfoEXT report_info = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT,
      .pfnUserCallback = OnMemory,
  };
  const bool report = memory_report && memory_feature.deviceMemoryReport;
  if (report) {
    *next = const_cast<VkDeviceDeviceMemoryReportCreateInfoEXT *>(&report_info);
  }

  vkGetPhysicalDeviceQueueFamilyProperties(context.gpu, &count, nullptr);
  std::vector<VkQueueFamilyProperties> families(count);
  vkGetPhysicalDeviceQueueFamilyProperties(context.gpu, &count,
                                           families.data());
  uint32_t family = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
      family = i;
    }
  }
  const float priority = 1.0f;
  const VkDeviceQueueCreateInfo queue = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = family,
      .queueCount = 1,
      .pQueuePriorities = &priority,
  };
  const VkDeviceCreateInfo device_info = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &offered,
      .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &queue,
      .enabledExtensionCount = static_cast<uint32_t>(extensions.size()),
      .ppEnabledExtensionNames = extensions.data(),
  };
  if (const VkResult result =
          vkCreateDevice(context.gpu, &device_info, nullptr, &context.device)) {
    Fail("vkCreateDevice", result);
  }
  if (context.has_statistics) {
    context.get_executables =
        reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
            vkGetDeviceProcAddr(context.device,
                                "vkGetPipelineExecutablePropertiesKHR"));
    context.get_statistics =
        reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
            vkGetDeviceProcAddr(context.device,
                                "vkGetPipelineExecutableStatisticsKHR"));
    context.get_representations =
        reinterpret_cast<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(
            vkGetDeviceProcAddr(
                context.device,
                "vkGetPipelineExecutableInternalRepresentationsKHR"));
    context.has_statistics = context.get_executables && context.get_statistics;
  }

  VkPhysicalDeviceDriverProperties driver = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
  VkPhysicalDeviceProperties2 properties = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
      .pNext = driver_properties ? &driver : nullptr,
  };
  vkGetPhysicalDeviceProperties2(context.gpu, &properties);
  const uint32_t api = properties.properties.apiVersion;
  std::printf("device\t%s\tdriver %s %s (0x%x)\tapi %u.%u.%u\tmemory_report=%d "
              "statistics=%d "
              "barycentric=%d interlock=%d robust=%d logic_op=%d "
              "extended_dynamic_state=%d "
              "scaled_vertex_formats=%d\n",
              properties.properties.deviceName, driver.driverName,
              driver.driverInfo, properties.properties.driverVersion,
              VK_VERSION_MAJOR(api), VK_VERSION_MINOR(api),
              VK_VERSION_PATCH(api), report, context.has_statistics,
              barycentric && barycentric_feature.fragmentShaderBarycentric,
              interlock && interlock_feature.fragmentShaderPixelInterlock,
              offered.features.robustBufferAccess, context.has_logic_op,
              context.has_extended_dynamic_state,
              IsVertexFormat(context, VK_FORMAT_R8G8B8A8_SSCALED));
}

/// Creates the emulator's pipeline layout (BUFFER_BINDINGS, TEXTURE_BINDINGS
/// and UTILITY_BINDINGS in vk_pipeline_cache.cpp) and a render pass with one
/// color and one depth-stencil attachment. Main thread, once.
void CreateLayoutAndPass(Context &context) {
  const VkShaderStageFlags v = VK_SHADER_STAGE_VERTEX_BIT,
                           g = VK_SHADER_STAGE_GEOMETRY_BIT,
                           f = VK_SHADER_STAGE_FRAGMENT_BIT;
  const VkDescriptorType ubo = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                         texel = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
                         sampler = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  const std::vector<std::vector<VkDescriptorSetLayoutBinding>> sets = {
      {{0, ubo, 1, v},
       {1, ubo, 1, v | g},
       {2, ubo, 1, f},
       {3, texel, 1, f},
       {4, texel, 1, f},
       {5, texel, 1, f},
       {6, ubo, 1, f}},
      {{0, sampler, 1, f}, {1, sampler, 1, f}, {2, sampler, 1, f}},
      {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, f}, {1, sampler, 1, f}},
  };
  std::vector<VkDescriptorSetLayout> layouts(sets.size());
  for (size_t i = 0; i < sets.size(); ++i) {
    const VkDescriptorSetLayoutCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = static_cast<uint32_t>(sets[i].size()),
        .pBindings = sets[i].data(),
    };
    if (const VkResult result = vkCreateDescriptorSetLayout(
            context.device, &info, nullptr, &layouts[i])) {
      Fail("vkCreateDescriptorSetLayout", result);
    }
  }
  const VkPipelineLayoutCreateInfo layout_info = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = static_cast<uint32_t>(layouts.size()),
      .pSetLayouts = layouts.data(),
  };
  if (const VkResult result = vkCreatePipelineLayout(
          context.device, &layout_info, nullptr, &context.layout)) {
    Fail("vkCreatePipelineLayout", result);
  }

  VkFormatProperties depth_properties;
  vkGetPhysicalDeviceFormatProperties(context.gpu, VK_FORMAT_D24_UNORM_S8_UINT,
                                      &depth_properties);
  const bool d24 = depth_properties.optimalTilingFeatures &
                   VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
  const auto attachment = [](VkFormat format) {
    return VkAttachmentDescription{
        .format = format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
        .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
  };
  const std::array attachments = {
      attachment(VK_FORMAT_R8G8B8A8_UNORM),
      attachment(d24 ? VK_FORMAT_D24_UNORM_S8_UINT
                     : VK_FORMAT_D32_SFLOAT_S8_UINT),
  };
  const VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_GENERAL};
  const VkAttachmentReference depth = {1, VK_IMAGE_LAYOUT_GENERAL};
  const VkSubpassDescription subpass = {
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color,
      .pDepthStencilAttachment = &depth,
  };
  const VkRenderPassCreateInfo pass_info = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .attachmentCount = static_cast<uint32_t>(attachments.size()),
      .pAttachments = attachments.data(),
      .subpassCount = 1,
      .pSubpasses = &subpass,
  };
  if (const VkResult result = vkCreateRenderPass(
          context.device, &pass_info, nullptr, &context.render_pass)) {
    Fail("vkCreateRenderPass", result);
  }
}

/// The module for a SPIR-V file, created on first use; ends the program when it
/// cannot be.
VkShaderModule Module(Context &context, const std::string &path, bool vertex) {
  if (const auto it = context.modules.find(path); it != context.modules.end()) {
    return it->second;
  }
  const std::vector<uint32_t> spirv = ReadSpirv(path);
  if (spirv.empty()) {
    std::fprintf(stderr, "error: cannot read SPIR-V from %s\n", path.c_str());
    std::exit(1);
  }
  const VkShaderModuleCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirv.size() * 4,
      .pCode = spirv.data(),
  };
  VkShaderModule module{};
  if (const VkResult result =
          vkCreateShaderModule(context.device, &info, nullptr, &module)) {
    Fail("vkCreateShaderModule", result);
  }
  if (vertex) {
    context.inputs[path] = VertexInputs(spirv);
  }
  return context.modules[path] = module;
}

/// Creates one pipeline as GraphicsPipeline::Build does. Returns the result
/// code and sets `pipeline`. Main thread.
VkResult CreatePipeline(Context &context, const Options &options,
                        const PipelineSpec &spec, VkPipeline &pipeline) {
  std::vector<VkPipelineShaderStageCreateInfo> stages;
  const auto stage = [&](VkShaderStageFlagBits bit, const std::string &path) {
    if (!path.empty()) {
      stages.push_back({
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = bit,
          .module = Module(context, path, bit == VK_SHADER_STAGE_VERTEX_BIT),
          .pName = "main",
      });
    }
  };
  stage(VK_SHADER_STAGE_VERTEX_BIT, spec.vs);
  stage(VK_SHADER_STAGE_GEOMETRY_BIT, spec.gs);
  stage(VK_SHADER_STAGE_FRAGMENT_BIT, spec.fs);

  std::vector<VkVertexInputAttributeDescription> attributes;
  std::vector<VkVertexInputBindingDescription> bindings = spec.bindings;
  for (const PicaAttribute &attribute : spec.attributes) {
    attributes.push_back(
        {attribute.location, attribute.binding,
         AttributeFormat(context, attribute.type, attribute.count),
         attribute.offset});
  }
  if (attributes.empty()) {
    for (const ShaderInput &input : context.inputs[spec.vs]) {
      attributes.push_back({input.location, 0, input.format,
                            static_cast<uint32_t>(attributes.size() * 16)});
    }
    if (!attributes.empty()) {
      bindings = {{0, static_cast<uint32_t>(attributes.size() * 16),
                   VK_VERTEX_INPUT_RATE_VERTEX}};
    }
  }
  const VkPipelineVertexInputStateCreateInfo vertex_input = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
      .vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size()),
      .pVertexBindingDescriptions = bindings.data(),
      .vertexAttributeDescriptionCount =
          static_cast<uint32_t>(attributes.size()),
      .pVertexAttributeDescriptions = attributes.data(),
  };
  const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
  };
  const VkPipelineRasterizationStateCreateInfo raster = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .cullMode = VK_CULL_MODE_NONE,
      .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
      .lineWidth = 1.0f,
  };
  const VkPipelineMultisampleStateCreateInfo multisample = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
  };
  const VkPipelineColorBlendAttachmentState blend_attachment = {
      .blendEnable = spec.blend,
      .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
      .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
      .colorBlendOp = VK_BLEND_OP_ADD,
      .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
      .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
      .alphaBlendOp = VK_BLEND_OP_ADD,
      .colorWriteMask = 0xF,
  };
  const VkPipelineColorBlendStateCreateInfo blend = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .logicOpEnable = !spec.blend && spec.logic && context.has_logic_op,
      .logicOp = VK_LOGIC_OP_COPY,
      .attachmentCount = 1,
      .pAttachments = &blend_attachment,
      .blendConstants = {1.0f, 1.0f, 1.0f, 1.0f},
  };
  const VkViewport viewport = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  const VkRect2D scissor = {{0, 0}, {1, 1}};
  const VkPipelineViewportStateCreateInfo viewport_state = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .viewportCount = 1,
      .pViewports = &viewport,
      .scissorCount = 1,
      .pScissors = &scissor,
  };
  std::vector<VkDynamicState> dynamic_states = {
      VK_DYNAMIC_STATE_VIEWPORT,
      VK_DYNAMIC_STATE_SCISSOR,
      VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
      VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
      VK_DYNAMIC_STATE_STENCIL_REFERENCE,
      VK_DYNAMIC_STATE_BLEND_CONSTANTS,
  };
  if (context.has_extended_dynamic_state) {
    dynamic_states.insert(dynamic_states.end(),
                          {VK_DYNAMIC_STATE_CULL_MODE_EXT,
                           VK_DYNAMIC_STATE_DEPTH_COMPARE_OP_EXT,
                           VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE_EXT,
                           VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT,
                           VK_DYNAMIC_STATE_FRONT_FACE_EXT,
                           VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY_EXT,
                           VK_DYNAMIC_STATE_STENCIL_OP_EXT,
                           VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE_EXT});
  }
  const VkPipelineDynamicStateCreateInfo dynamic = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .dynamicStateCount = static_cast<uint32_t>(dynamic_states.size()),
      .pDynamicStates = dynamic_states.data(),
  };
  const VkStencilOpState stencil = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
                                    VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS};
  const VkPipelineDepthStencilStateCreateInfo depth = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
      .depthTestEnable = VK_TRUE,
      .depthWriteEnable = VK_TRUE,
      .depthCompareOp = VK_COMPARE_OP_LESS,
      .front = stencil,
      .back = stencil,
  };
  VkPipelineCreateFlags flags = 0;
  if (context.has_statistics && options.statistics) {
    flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
  }
  if (context.has_statistics && !options.ir_folder.empty()) {
    flags |= VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
  }
  const VkGraphicsPipelineCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .flags = flags,
      .stageCount = static_cast<uint32_t>(stages.size()),
      .pStages = stages.data(),
      .pVertexInputState = &vertex_input,
      .pInputAssemblyState = &input_assembly,
      .pViewportState = &viewport_state,
      .pRasterizationState = &raster,
      .pMultisampleState = &multisample,
      .pDepthStencilState = &depth,
      .pColorBlendState = &blend,
      .pDynamicState = &dynamic,
      .layout = context.layout,
      .renderPass = context.render_pass,
  };
  return vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1, &info,
                                   nullptr, &pipeline);
}

/// A file name part made of `text`: anything but letters and digits becomes
/// "_".
std::string FilePart(const char *text) {
  std::string part{text};
  for (char &c : part) {
    if (!std::isalnum(static_cast<unsigned char>(c))) {
      c = '_';
    }
  }
  return part;
}

/// Prints the "stat" lines of a pipeline and writes its internal
/// representations. Main thread.
void PrintStatistics(const Context &context, const Options &options,
                     const std::string &name, VkPipeline pipeline) {
  const VkPipelineInfoKHR pipeline_info = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR,
      .pipeline = pipeline,
  };
  uint32_t count = 0;
  context.get_executables(context.device, &pipeline_info, &count, nullptr);
  std::vector<VkPipelineExecutablePropertiesKHR> executables(
      count, {.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  context.get_executables(context.device, &pipeline_info, &count,
                          executables.data());
  for (uint32_t i = 0; i < count; ++i) {
    const VkPipelineExecutableInfoKHR executable = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,
        .pipeline = pipeline,
        .executableIndex = i,
    };
    uint32_t statistic_count = 0;
    context.get_statistics(context.device, &executable, &statistic_count,
                           nullptr);
    std::vector<VkPipelineExecutableStatisticKHR> statistics(
        statistic_count,
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    context.get_statistics(context.device, &executable, &statistic_count,
                           statistics.data());
    for (const auto &statistic : statistics) {
      std::printf("stat\t%s\t%s\t%s\t", name.c_str(), executables[i].name,
                  statistic.name);
      switch (statistic.format) {
      case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
        std::printf("%u\n", statistic.value.b32);
        break;
      case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
        std::printf("%" PRId64 "\n", statistic.value.i64);
        break;
      case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
        std::printf("%" PRIu64 "\n", statistic.value.u64);
        break;
      default:
        std::printf("%g\n", statistic.value.f64);
        break;
      }
    }
    if (options.ir_folder.empty() || !context.get_representations) {
      continue;
    }
    // Asked twice: once for the sizes, once for the text.
    uint32_t ir_count = 0;
    context.get_representations(context.device, &executable, &ir_count,
                                nullptr);
    std::vector<VkPipelineExecutableInternalRepresentationKHR> representations(
        ir_count,
        {.sType =
             VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
    context.get_representations(context.device, &executable, &ir_count,
                                representations.data());
    std::vector<std::vector<char>> data(ir_count);
    for (uint32_t r = 0; r < ir_count; ++r) {
      data[r].resize(representations[r].dataSize);
      representations[r].pData = data[r].data();
    }
    context.get_representations(context.device, &executable, &ir_count,
                                representations.data());
    for (uint32_t r = 0; r < ir_count; ++r) {
      const std::string path = options.ir_folder + "/" + name + "." +
                               FilePart(executables[i].name) + "." +
                               FilePart(representations[r].name) + ".txt";
      std::ofstream{path, std::ios::binary}.write(
          data[r].data(),
          static_cast<std::streamsize>(representations[r].dataSize));
      std::printf("ir\t%s\t%s\t%s\t%zu bytes\t%s\n", name.c_str(),
                  executables[i].name, representations[r].name,
                  representations[r].dataSize, path.c_str());
    }
  }
}

/// Prints the memory reports in [from, to) as "event" lines. Main thread.
void PrintEvents(const std::string &name, size_t from, size_t to) {
  std::scoped_lock lock{memory_mutex};
  for (size_t i = from; i < to; ++i) {
    const MemoryEvent &event = memory_events[i];
    std::printf("event\t%s\ttype=%d\tobject_type=%d\tobject=0x%" PRIx64
                "\tid=0x%" PRIx64 "\tsize=%" PRIu64 "\tother_thread=%d\n",
                name.c_str(), event.type, event.object_type, event.object,
                event.id, event.size, event.other_thread);
  }
}

} // namespace

int main(int argc, char **argv) {
  main_thread = std::this_thread::get_id();
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--repeat" && i + 1 < argc) {
      options.repeat = std::max(1, std::atoi(argv[++i]));
    } else if (arg == "--ir" && i + 1 < argc) {
      options.ir_folder = argv[++i];
    } else if (arg == "--keep") {
      options.keep = true;
    } else if (arg == "--no-stats") {
      options.statistics = false;
    } else if (arg == "--no-robust") {
      options.robust = false;
    } else if (arg == "--eds") {
      options.extended_dynamic_state = true;
    } else if (arg == "--events") {
      options.events = true;
    } else if (arg[0] != '-' && options.manifest.empty()) {
      options.manifest = arg;
    } else {
      Fail("usage: claudhar-pipeline-cost [--repeat N] [--keep] [--no-stats] "
           "[--no-robust] "
           "[--eds] [--ir DIR] [--events] MANIFEST");
    }
  }
  if (options.manifest.empty()) {
    Fail("no manifest given");
  }
  const std::vector<PipelineSpec> specs = ReadManifest(options.manifest);

  Context context;
  CreateDevice(context, options);
  CreateLayoutAndPass(context);
  const size_t start = MemoryMark();

  std::vector<VkPipeline> kept;
  for (const PipelineSpec &spec : specs) {
    // The modules first, so that their memory is not counted as the pipeline's.
    Module(context, spec.vs, true);
    Module(context, spec.fs, false);
    if (!spec.gs.empty()) {
      Module(context, spec.gs, false);
    }
    for (unsigned copy = 0; copy < options.repeat; ++copy) {
      const std::string name = options.repeat > 1
                                   ? spec.name + "#" + std::to_string(copy)
                                   : spec.name;
      const size_t before = MemoryMark();
      const auto begin = std::chrono::steady_clock::now();
      VkPipeline pipeline{};
      const VkResult result = CreatePipeline(context, options, spec, pipeline);
      const double ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - begin)
                            .count();
      const size_t created = MemoryMark();
      const Held held =
          HeldBetween(before, created, reinterpret_cast<uint64_t>(pipeline));
      if (result == VK_SUCCESS && context.has_statistics &&
          options.statistics && copy == 0) {
        PrintStatistics(context, options, name, pipeline);
      }
      uint64_t returned = 0;
      const bool keep = options.keep || options.repeat > 1;
      if (result == VK_SUCCESS && keep) {
        kept.push_back(pipeline);
      } else if (result == VK_SUCCESS) {
        const size_t alive = MemoryMark();
        vkDestroyPipeline(context.device, pipeline, nullptr);
        returned = FreedBetween(alive, MemoryMark());
      }
      std::printf("pipe\t%s\tresult=%d\tms=%.1f\tpipeline_kib=%" PRIu64
                  "\tother_kib=%" PRIu64 "\thandle_kib=%" PRIu64
                  "\tevents=%u\tother_threads=%u\tfailed=%u\t",
                  name.c_str(), result, ms, held.pipeline >> 10,
                  held.other >> 10, held.handle >> 10, held.events,
                  held.other_threads, held.failed);
      if (keep) {
        std::printf("kept\n");
      } else {
        std::printf("returned_kib=%" PRIu64 "\n", returned >> 10);
      }
      if (options.events) {
        PrintEvents(name, before, MemoryMark());
      }
      std::fflush(stdout);
    }
  }
  const Held total = HeldBetween(start, MemoryMark(), 0);
  std::printf("total\tpipelines_kept=%zu\tpipeline_kib=%" PRIu64
              "\tother_kib=%" PRIu64 "\n",
              kept.size(), total.pipeline >> 10, total.other >> 10);
  for (const VkPipeline pipeline : kept) {
    vkDestroyPipeline(context.device, pipeline, nullptr);
  }
  // The process ends here; the driver frees the rest.
  return 0;
}
