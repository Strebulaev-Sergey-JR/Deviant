// Turns blocks that an encoder made of pictures into what stands in for them, and compares how both
// look. ETC2 and EAC are read here by the description of the formats, ASTC by the program given.
// Usage: bcn_quality ASTCENC_PROGRAM
#include "bc.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

using namespace test;

namespace bcn {
std::vector<uint32_t> makeTables();
}

namespace {

constexpr uint32_t kDecode[] = {
#include "decode.spv.inc"
};
constexpr uint32_t kEtc2[] = {
#include "etc2.spv.inc"
};
constexpr uint32_t kEac[] = {
#include "eac.spv.inc"
};
constexpr uint32_t kAstc[] = {
#include "astc.spv.inc"
};

#define CHECK(call) \
    do { \
        VkResult result_ = (call); \
        if (result_ != VK_SUCCESS) { \
            std::printf("%s:%d: %s = %d\n", __FILE__, __LINE__, #call, result_); \
            std::exit(1); \
        } \
    } while (0)

constexpr uint32_t W = 64, H = 64;  // in blocks

uint32_t blockBytes(VkFormat f) {
    return f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK ? 8 : 16;
}

struct Buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    uint8_t* data;
};

struct Gpu {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkDescriptorSetLayout setLayout;
    VkPipelineLayout layout;
    VkDescriptorPool descriptors;
    VkDescriptorSet set;
    Buffer source, target, tables;

    Buffer buffer(VkDeviceSize size) {
        Buffer b;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        CHECK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        while (!(req.memoryTypeBits >> alloc.memoryTypeIndex & 1) ||
               (memory.memoryTypes[alloc.memoryTypeIndex].propertyFlags & wanted) != wanted)
            alloc.memoryTypeIndex++;
        CHECK(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
        CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
        CHECK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.data)));
        return b;
    }

    Gpu() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo make{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        make.pApplicationInfo = &app;
        CHECK(vkCreateInstance(&make, nullptr, &instance));
        uint32_t count = 1;
        VkResult res = vkEnumeratePhysicalDevices(instance, &count, &physical);
        if (res != VK_INCOMPLETE) CHECK(res);
        float priority = 1;
        VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queues.queueCount = 1;
        queues.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queues;
        CHECK(vkCreateDevice(physical, &info, nullptr, &device));
        vkGetDeviceQueue(device, 0, 0, &queue);
        VkCommandPoolCreateInfo pools{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        CHECK(vkCreateCommandPool(device, &pools, nullptr, &pool));
        VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commands.commandPool = pool;
        commands.commandBufferCount = 1;
        CHECK(vkAllocateCommandBuffers(device, &commands, &cmd));

        VkDescriptorSetLayoutBinding bindings[3] = {};
        for (uint32_t i = 0; i < 3; i++) bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sets.bindingCount = 3;
        sets.pBindings = bindings;
        CHECK(vkCreateDescriptorSetLayout(device, &sets, nullptr, &setLayout));
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
        VkPipelineLayoutCreateInfo layouts{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layouts.setLayoutCount = 1;
        layouts.pSetLayouts = &setLayout;
        layouts.pushConstantRangeCount = 1;
        layouts.pPushConstantRanges = &range;
        CHECK(vkCreatePipelineLayout(device, &layouts, nullptr, &layout));

        source = buffer(W * H * 16);
        target = buffer(W * H * 128);
        auto start = std::chrono::steady_clock::now();
        const std::vector<uint32_t> all = bcn::makeTables();
        std::printf("tables: %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        tables = buffer(all.size() * 4);
        std::memcpy(tables.data, all.data(), all.size() * 4);

        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3};
        VkDescriptorPoolCreateInfo many{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        many.maxSets = 1;
        many.poolSizeCount = 1;
        many.pPoolSizes = &size;
        CHECK(vkCreateDescriptorPool(device, &many, nullptr, &descriptors));
        VkDescriptorSetAllocateInfo one{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        one.descriptorPool = descriptors;
        one.descriptorSetCount = 1;
        one.pSetLayouts = &setLayout;
        CHECK(vkAllocateDescriptorSets(device, &one, &set));
        VkDescriptorBufferInfo buffers[3] = {{source.buffer, 0, VK_WHOLE_SIZE}, {target.buffer, 0, VK_WHOLE_SIZE}, {tables.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = 3;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = buffers;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }

    // Runs a shader over W x H blocks; returns what it wrote.
    std::vector<uint8_t> run(const uint32_t* code, size_t size, VkFormat format, const std::vector<uint8_t>& blocks, size_t bytes) {
        std::memcpy(source.data, blocks.data(), blocks.size());
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.codeSize = size;
        module.pCode = code;
        const int32_t which = format - VK_FORMAT_BC1_RGB_UNORM_BLOCK;
        const VkSpecializationMapEntry entry{0, 0, 4};
        const VkSpecializationInfo special{1, &entry, 4, &which};
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.pName = "main";
        info.stage.pSpecializationInfo = &special;
        info.layout = layout;
        CHECK(vkCreateShaderModule(device, &module, nullptr, &info.stage.module));
        VkPipeline pipeline;
        CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
        CHECK(vkResetCommandPool(device, pool, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &begin));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        const uint32_t push[6] = {0, W * blockBytes(format) / 4, 0, W, H, 1};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
        vkCmdDispatch(cmd, W / 8, H / 8, 1);
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyShaderModule(device, info.stage.module, nullptr);
        return {target.data, target.data + bytes};
    }
};

// Texels of the whole picture in steps of eight bits, rows one after another.
using Texels = std::vector<Color>;

uint64_t bigEndian(const uint8_t* b) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | b[i];
    return v;
}

int limited(int v, int least, int most) { return std::min(std::max(v, least), most); }

// ETC2 with see-through texels, but for the even slopes, which are never written.
bool readEtc2(const uint8_t* block, Tile* out) {
    static const int steps[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    static const int wide[8] = {3, 6, 11, 16, 23, 32, 41, 64};
    const uint64_t v = bigEndian(block);
    auto field = [&](int from, int count) { return int(v >> from & ((1u << count) - 1)); };
    auto extended = [](int x) { return x << 3 | x >> 2; };
    const bool whole = field(33, 1);
    int base[3], other[3];
    int over = -1;
    for (int c = 0; c < 3; c++) {
        const int down = field(56 - 8 * c, 3);
        base[c] = field(59 - 8 * c, 5);
        other[c] = base[c] + (down > 3 ? down - 8 : down);
        if (over < 0 && (other[c] < 0 || other[c] > 31)) over = c;
    }
    if (over == 2) return false;
    int paints[4][3];
    if (over == 0) {
        const int a[3] = {field(59, 2) << 2 | field(56, 2), field(52, 4), field(48, 4)}, b[3] = {field(44, 4), field(40, 4), field(36, 4)};
        const int d = wide[field(34, 2) << 1 | field(32, 1)];
        for (int c = 0; c < 3; c++) {
            paints[0][c] = a[c] * 17;
            paints[1][c] = limited(b[c] * 17 + d, 0, 255);
            paints[2][c] = b[c] * 17;
            paints[3][c] = limited(b[c] * 17 - d, 0, 255);
        }
    } else if (over == 1) {
        const int a[3] = {field(59, 4), field(56, 3) << 1 | field(52, 1), field(51, 1) << 3 | field(47, 3)};
        const int b[3] = {field(43, 4), field(39, 4), field(35, 4)};
        const int more = (a[0] << 8 | a[1] << 4 | a[2]) >= (b[0] << 8 | b[1] << 4 | b[2]);
        const int d = wide[field(34, 1) << 2 | field(32, 1) << 1 | more];
        for (int c = 0; c < 3; c++) {
            paints[0][c] = limited(a[c] * 17 + d, 0, 255);
            paints[1][c] = limited(a[c] * 17 - d, 0, 255);
            paints[2][c] = limited(b[c] * 17 + d, 0, 255);
            paints[3][c] = limited(b[c] * 17 - d, 0, 255);
        }
    }
    for (int i = 0; i < 16; i++) {
        const int x = i % 4, y = i / 4, at = x * 4 + y, index = field(16 + at, 1) << 1 | field(at, 1);
        Color& c = (*out)[size_t(i)];
        c[3] = 255;
        if (!whole && index == 2) {
            c = {0, 0, 0, 0};
            continue;
        }
        const bool second = (field(32, 1) ? y : x) > 1;
        const int* s = steps[second ? field(34, 3) : field(37, 3)];
        int off = index & 1 ? s[1] : whole ? s[0] : 0;
        if (index & 2) off = -off;
        for (int k = 0; k < 3; k++)
            c[size_t(k)] = float(over < 0 ? limited(extended(second ? other[k] : base[k]) + off, 0, 255) : paints[index][k]);
    }
    return true;
}

// EAC with eleven bits, from 0 or -1 to 1.
void readEac(const uint8_t* block, bool sign, float* out) {
    static const int offs[128] = {
#include "../eac.inc"
    };
    const uint64_t v = bigEndian(block);
    const int factor = int(v >> 52 & 15), way = int(v >> 48 & 15);
    int base = int(v >> 56);
    if (sign && base > 127) base -= 256;
    for (int i = 0; i < 16; i++) {
        const int off = offs[8 * way + int(v >> (45 - 3 * (i % 4 * 4 + i / 4)) & 7)] * (factor ? factor * 8 : 1);
        out[i] = sign ? float(limited(base * 8 + off, -1023, 1023)) / 1023 : float(limited(base * 8 + 4 + off, 0, 2047)) / 2047;
    }
}

Texels readAstc(const std::string& program, const std::vector<uint8_t>& blocks) {
    FILE* f = std::fopen("test.astc", "wb");
    const uint8_t head[16] = {0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, W * 4 & 255, W * 4 >> 8, 0, H * 4 & 255, H * 4 >> 8, 0, 1, 0, 0};
    std::fwrite(head, 1, 16, f);
    std::fwrite(blocks.data(), 1, blocks.size(), f);
    std::fclose(f);
    std::remove("test.tga");
    if (std::system((program + " -dl test.astc test.tga -silent").c_str())) std::printf("could not decode\n");
    Texels out(W * H * 16);
    f = std::fopen("test.tga", "rb");
    uint8_t info[18];
    if (!f || std::fread(info, 1, 18, f) != 18) return out;
    std::vector<uint8_t> texels(out.size() * 4);
    const size_t bytes = info[16] / 8;
    std::fseek(f, 18 + info[0], SEEK_SET);
    size_t got = 0;
    if (info[2] & 8) {
        // Runs of the same colour are written once.
        for (int count; got < out.size() && (count = std::fgetc(f)) != EOF;) {
            const size_t many = size_t(count & 127) + 1;
            if (got + many > out.size() || !std::fread(&texels[got * bytes], bytes, count & 128 ? 1 : many, f)) break;
            for (size_t k = 1; k < many && (count & 128); k++) std::memcpy(&texels[(got + k) * bytes], &texels[got * bytes], bytes);
            got += many;
        }
    } else {
        got = std::fread(texels.data(), bytes, out.size(), f);
    }
    std::fclose(f);
    if (got != out.size() || bytes < 3) {
        std::printf("could not read what was decoded\n");
        return out;
    }
    for (size_t y = 0; y < H * 4; y++)
        for (size_t x = 0; x < W * 4; x++) {
            const uint8_t* p = &texels[((info[17] & 0x20 ? y : H * 4 - 1 - y) * W * 4 + x) * bytes];
            out[y * W * 4 + x] = {float(p[2]), float(p[1]), float(p[0]), bytes == 4 ? float(p[3]) : 255};
        }
    return out;
}

int failed = 0;
void expect(bool good, const char* format, ...) __attribute__((format(printf, 2, 3)));
void expect(bool good, const char* format, ...) {
    std::printf(good ? "ok     " : "FAILED ");
    va_list list;
    va_start(list, format);
    std::vprintf(format, list);
    va_end(list);
    std::printf("\n");
    failed += !good;
}

struct Kind {
    VkFormat format;
    const char* name;
    const uint32_t* code;
    size_t size;
    size_t channels;
    float wanted[Pictures];  // decibels at least
};

// What both show of blocks, as numbers from 0 to 255.
bool look(Gpu& g, const std::string& program, const Kind& k, const std::vector<uint8_t>& blocks, Texels* before, Texels* after) {
    before->assign(W * H * 16, Color{0, 0, 0, 255});
    *after = *before;
    const bool sign = k.format == VK_FORMAT_BC4_SNORM_BLOCK || k.format == VK_FORMAT_BC5_SNORM_BLOCK;
    const size_t each = k.channels > 2 ? 4 : k.channels;
    const std::vector<uint8_t> plain = g.run(kDecode, sizeof(kDecode), k.format, blocks, W * H * 16 * each);
    for (size_t i = 0; i < before->size(); i++)
        for (size_t c = 0; c < each; c++) {
            const uint8_t v = plain[i * each + c];
            (*before)[i][c] = sign ? std::fmax(-127.0f, float(int8_t(v))) * 255 / 127 : v;
        }
    const std::vector<uint8_t> made = g.run(k.code, k.size, k.format, blocks, blocks.size());
    if (k.code == kAstc) {
        *after = readAstc(program, made);
        return true;
    }
    bool good = true;
    for (uint32_t b = 0; b < W * H; b++) {
        Tile t{};
        if (k.code == kEtc2) {
            good &= readEtc2(&made[b * 8], &t);
        } else {
            for (size_t c = 0; c < k.channels; c++) {
                float numbers[16];
                readEac(&made[(b * k.channels + c) * 8], sign, numbers);
                for (size_t i = 0; i < 16; i++) t[i][c] = numbers[i] * 255;
            }
        }
        for (uint32_t i = 0; i < 16; i++) (*after)[(b / W * 4 + i / 4) * W * 4 + b % W * 4 + i % 4] = t[i];
    }
    return good;
}

double decibels(const Texels& a, const Texels& b, size_t channels) {
    double sum = 0;
    for (size_t i = 0; i < a.size(); i++)
        for (size_t c = 0; c < channels; c++) sum += double(a[i][c] - b[i][c]) * (a[i][c] - b[i][c]);
    return sum <= 0 ? 99 : 10 * std::log10(255.0 * 255.0 * double(a.size() * channels) / sum);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Gpu g;
#define SHADER(code) code, sizeof(code)
    const Kind kinds[] = {
        {VK_FORMAT_BC1_RGB_UNORM_BLOCK, "BC1", SHADER(kEtc2), 3, {39, 37, 41, 40}},
        {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1 with holes", SHADER(kEtc2), 4, {40, 38, 43, 41}},
        {VK_FORMAT_BC2_UNORM_BLOCK, "BC2", SHADER(kAstc), 4, {53, 60, 41, 57}},
        {VK_FORMAT_BC3_UNORM_BLOCK, "BC3", SHADER(kAstc), 4, {53, 60, 41, 57}},
        {VK_FORMAT_BC4_UNORM_BLOCK, "BC4", SHADER(kEac), 1, {49, 47, 46, 50}},
        {VK_FORMAT_BC4_SNORM_BLOCK, "BC4 with sign", SHADER(kEac), 1, {43, 40, 40, 44}},
        {VK_FORMAT_BC5_UNORM_BLOCK, "BC5", SHADER(kEac), 2, {49, 46, 47, 51}},
        {VK_FORMAT_BC5_SNORM_BLOCK, "BC5 with sign", SHADER(kEac), 2, {43, 39, 41, 45}},
        {VK_FORMAT_BC7_UNORM_BLOCK, "BC7", SHADER(kAstc), 4, {49, 52, 42, 50}},
    };
    for (const Kind& k : kinds) {
        const size_t bytes = blockBytes(k.format);
        std::vector<uint8_t> blocks(W * H * bytes);
        Texels before, after;
        for (int p = 0; p < Pictures; p++) {
            Texels picture(W * H * 16);
            for (uint32_t b = 0; b < W * H; b++) {
                const Tile t = tile(Picture(p), b % W, b / W);
                encodeBlock(k.format, t, &blocks[b * bytes]);
                for (uint32_t i = 0; i < 16; i++) picture[(b / W * 4 + i / 4) * W * 4 + b % W * 4 + i % 4] = t[i];
            }
            const bool good = look(g, argv[1], k, blocks, &before, &after);
            const double is = decibels(before, after, k.channels);
            const bool sign = k.format == VK_FORMAT_BC4_SNORM_BLOCK || k.format == VK_FORMAT_BC5_SNORM_BLOCK;
            // The blocks with a sign hold other numbers than the picture.
            char lost[48] = "";
            if (!sign) std::snprintf(lost, sizeof lost, ", which are %.1f from the picture", decibels(before, picture, k.channels));
            expect(good && is >= k.wanted[p], "%-14s %-9s %.1f dB from the blocks%s", k.name, kPictures[p], is, lost);
        }

        // One colour or number for a whole block, as far as the blocks can say it, comes out the same to
        // the eighth bit; what is even must not begin to have steps.
        for (uint32_t b = 0; b < W * H; b++) {
            Tile t;
            const uint32_t n = noise(b);
            t.fill({float(b % 256), float(n & 255), float(n >> 8 & 255), k.format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK ? 255 : float(n >> 16 & 255)});
            encodeBlock(k.format, t, &blocks[b * bytes]);
        }
        bool good = look(g, argv[1], k, blocks, &before, &after);
        float most = 0;
        for (size_t i = 0; i < before.size(); i++)
            for (size_t c = 0; c < k.channels; c++) most = std::max(most, std::fabs(before[i][c] - after[i][c]));
        const float allowed = k.code == kEtc2 ? 4.01f : k.code == kEac ? 0.13f : 0;
        expect(good && most <= allowed, "%-14s even      off by %.2f at most", k.name, double(most));

        // Whatever the bits are, what is written can be read.
        std::mt19937 random(uint32_t(k.format));
        for (uint8_t& byte : blocks) byte = uint8_t(random());
        good = look(g, argv[1], k, blocks, &before, &after);
        const double is = decibels(before, after, k.channels);
        expect(good && is > 21, "%-14s noise     %.1f dB", k.name, is);
    }
    std::printf("%d failed\n", failed);
    return failed != 0;
}
