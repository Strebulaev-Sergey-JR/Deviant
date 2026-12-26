// What the phone's own driver makes of shaders: how much is worked out for each pixel, how much of that with
// half the bits, and how long the chip waits. It asks Turnip, which takes this machine for an Adreno 610.
// The work that measures how fast the chip runs has to be what is reckoned with: one step of the chip for each
// number that is multiplied and added.
// Usage: compiled FOLDER [NAME...]
// The folder holds NAME.WAY.spv, as test.exe leaves them there; of each NAME it also shows the machine code.
#include "../../src/ticks.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#define MUST(x) do { if (VkResult r = (x); r != VK_SUCCESS) { printf("%s: %d\n", #x, r); exit(1); } } while (0)

static VkDevice device;
static bool told = false;

static std::vector<uint32_t> read(const std::filesystem::path& path) {
    std::vector<uint32_t> words(std::filesystem::file_size(path) / 4);
    std::ifstream(path, std::ios::binary).read(reinterpret_cast<char*>(words.data()), std::streamsize(words.size() * 4));
    return words;
}

// The layout a shader needs, from what it says of its variables.
static std::vector<VkDescriptorSetLayoutBinding> bindingsOf(const std::vector<uint32_t>& code, uint32_t& set) {
    struct Type {
        uint32_t op, a, b;
    };
    std::map<uint32_t, Type> types;
    std::map<uint32_t, uint32_t> at;
    std::vector<VkDescriptorSetLayoutBinding> out;
    set = 0;
    for (size_t i = 5; i < code.size(); i += code[i] >> 16) {
        const uint32_t *w = &code[i], op = w[0] & 0xFFFF, n = w[0] >> 16;
        if (op == 71 && n > 3 && w[2] == 33) at[w[1]] = w[3];
        if (op == 71 && n > 3 && w[2] == 34) set = w[3];
        if (op == 25) types[w[1]] = {op, w[3], w[7]};             // an image: its dimension, and whether it is written to
        if (op == 26 || op == 27) types[w[1]] = {op, 0, 0};
        if (op == 32) types[w[1]] = {op, w[2], w[3]};             // a pointer: where to, and to what
        if (op != 59 || !at.count(w[2])) continue;
        const Type to = types[types[w[1]].b];
        VkDescriptorSetLayoutBinding b = {at[w[2]], VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
        if (w[3] == 12) b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (to.op == 26) b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        if (to.op == 27) b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if (to.op == 25 && to.a == 5) b.descriptorType = to.b == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
        else if (to.op == 25) b.descriptorType = to.b == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        out.push_back(b);
    }
    return out;
}

using Numbers = std::map<std::string, double>;

// Only the part with the pixels: what comes before it would decide which numbers it gets. Or, with [work], a
// compute shader. The machine code goes to [show].
static Numbers compiled(const std::vector<uint32_t>& code, std::string* show, bool work = false) {
    uint32_t set;
    const auto bindings = bindingsOf(code, set);
    std::vector<VkDescriptorSetLayout> sets(set + 1);
    for (uint32_t k = 0; k <= set; k++) {
        VkDescriptorSetLayoutCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = k == set ? uint32_t(bindings.size()) : 0;
        info.pBindings = bindings.data();
        MUST(vkCreateDescriptorSetLayout(device, &info, nullptr, &sets[k]));
    }
    VkPipelineLayoutCreateInfo places = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    places.setLayoutCount = uint32_t(sets.size());
    places.pSetLayouts = sets.data();
    const VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 128};
    places.pushConstantRangeCount = work;
    places.pPushConstantRanges = &push;
    VkPipelineLayout layout;
    MUST(vkCreatePipelineLayout(device, &places, nullptr, &layout));
    VkShaderModuleCreateInfo words = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    words.codeSize = code.size() * 4;
    words.pCode = code.data();
    VkPipelineShaderStageCreateInfo stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = work ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    stage.pName = "main";
    MUST(vkCreateShaderModule(device, &words, nullptr, &stage.module));
    VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkGraphicsPipelineLibraryCreateInfoEXT part = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, &rendering};
    part.flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT;
    VkPipelineMultisampleStateCreateInfo samples = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &part};
    info.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | (show ? VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR : 0);
    info.stageCount = 1;
    info.pStages = &stage;
    info.pMultisampleState = &samples;
    info.pDepthStencilState = &depth;
    info.layout = layout;
    VkPipeline pipeline;
    if (work) {
        VkComputePipelineCreateInfo all = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        all.flags = info.flags & ~VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
        all.stage = stage;
        all.layout = layout;
        MUST(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &all, nullptr, &pipeline));
    } else {
        MUST(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    }

#define GET(name) auto name = reinterpret_cast<PFN_vk##name##KHR>(vkGetDeviceProcAddr(device, "vk" #name "KHR"))
    GET(GetPipelineExecutableStatistics);
    GET(GetPipelineExecutableInternalRepresentations);
    VkPipelineExecutableInfoKHR which = {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, nullptr, pipeline, 0};
    uint32_t n = 0;
    MUST(GetPipelineExecutableStatistics(device, &which, &n, nullptr));
    std::vector<VkPipelineExecutableStatisticKHR> all(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    MUST(GetPipelineExecutableStatistics(device, &which, &n, all.data()));
    Numbers out;
    for (auto& s : all) out[s.name] = s.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR ? s.value.f64 : s.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR ? s.value.b32 : double(s.value.u64);
    if (!told) {
        told = true;
        for (auto& s : all) printf("  %s: %s\n", s.name, s.description);
    }
    if (show) {
        MUST(GetPipelineExecutableInternalRepresentations(device, &which, &n, nullptr));
        std::vector<VkPipelineExecutableInternalRepresentationKHR> texts(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
        MUST(GetPipelineExecutableInternalRepresentations(device, &which, &n, texts.data()));
        std::vector<std::vector<char>> room(n);
        for (uint32_t k = 0; k < n; k++) room[k].resize(texts[k].dataSize + 1), texts[k].pData = room[k].data();
        MUST(GetPipelineExecutableInternalRepresentations(device, &which, &n, texts.data()));
        // The last of these is what the chip runs.
        if (n) *show = room[n - 1].data();
    }
    vkDestroyPipeline(device, pipeline, nullptr);
    vkDestroyShaderModule(device, stage.module, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    for (auto s : sets) vkDestroyDescriptorSetLayout(device, s, nullptr);
    return out;
}

static bool ticksAsReckoned() {
    std::string text;
    Numbers n = compiled(gd::ticks(), &text, true);
    // As "(sy)(rpt3)mad.f32 r0.x, ...": one for each number, and it is repeated without a wait.
    uint32_t both = 0, apart = 0, waits = 0;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        const auto times = [&](const char* mark) {
            const size_t at = line.find(mark);
            return at == std::string::npos ? 0u : uint32_t(atoi(line.c_str() + at + strlen(mark)));
        };
        const uint32_t each = times("(rpt") + 1;
        if (line.find("mad.f32") != std::string::npos) both += each;
        if (line.find("mul.f") != std::string::npos || line.find("add.f") != std::string::npos) apart += each;
        waits += times("(nop");
    }
    const uint32_t wanted = gd::STEPS * gd::NUMBERS;
    const bool good = both >= wanted && both < wanted + 8 && apart < 16 && n["NOPs Count"] < 32;
    printf("the chip's clock: %u times both, %u times one alone, %u waits, %.0f in all\n", both, apart, waits, n["Instruction Count"]);
    if (!good) printf("%s\nnot what is reckoned with, %u times both\n", text.c_str(), wanted);
    return good;
}

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo create = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    VkInstance instance;
    MUST(vkCreateInstance(&create, nullptr, &instance));
    uint32_t one = 1;
    VkPhysicalDevice chip;
    vkEnumeratePhysicalDevices(instance, &one, &chip);
    if (!one) return printf("no chip\n"), 1;
    VkPhysicalDeviceProperties is;
    vkGetPhysicalDeviceProperties(chip, &is);
    printf("%s\n", is.deviceName);

    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR figures = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT parts = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT, &figures};
    VkPhysicalDeviceVulkan13Features newer = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &parts};
    VkPhysicalDeviceVulkan12Features new12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &newer};
    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &new12};
    vkGetPhysicalDeviceFeatures2(chip, &features);
    const char* names[] = {VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME};
    float first = 1;
    VkDeviceQueueCreateInfo queue = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueCount = 1;
    queue.pQueuePriorities = &first;
    VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = 3;
    info.ppEnabledExtensionNames = names;
    MUST(vkCreateDevice(chip, &info, nullptr, &device));

    std::vector<std::filesystem::path> files;
    for (auto& f : std::filesystem::directory_iterator(argv[1]))
        if (f.path().extension() == ".spv") files.push_back(f.path());
    std::sort(files.begin(), files.end());
    std::map<std::string, Numbers> sums;
    printf("%-28s %6s %6s %6s %6s %6s %6s %6s %6s\n", "", "all", "empty", "change", "full", "half", "ss", "sy", "waves");
    auto line = [](const char* name, Numbers& n) {
        printf("%-28s", name);
        for (auto what : {"Instruction Count", "NOPs Count", "COV Count", "Registers used", "Half-registers used", "Estimated cycles stalled on SS", "Estimated cycles stalled on SY", "Max Waves Per Core"})
            printf(" %6.0f", n[what]);
        printf("\n");
    };
    for (auto& f : files) {
        const std::string name = f.stem().string(), way = f.stem().extension().string();
        const bool show = std::find(argv + 2, argv + argc, f.stem().stem().string()) != argv + argc;
        std::string text;
        Numbers n = compiled(read(f), show ? &text : nullptr);
        if (show) printf("%s\n", text.c_str());
        line(name.c_str(), n);
        for (auto& [what, much] : n) sums[way][what] += much;
    }
    for (auto& [way, n] : sums) line(("all " + way).c_str(), n);
    return files.empty() || !ticksAsReckoned();
}
