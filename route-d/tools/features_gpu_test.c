// features_gpu_test.c -- the CPU feature builder against its compute twin, bit for bit.
// Build: tools/build_features_test.bat (glslangValidator makes features_gpu.spv first).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#include "nr_image.h"

static int fails;
static void ok(const char *w) { printf("  [ok  ] %s\n", w); }
static void bad(const char *w, int code) { printf("  [FAIL] %s (%d)\n", w, code); fails++; }

static VkBuffer make(VkDevice dev, VkPhysicalDeviceMemoryProperties *mp, size_t bytes, void **map, VkDeviceMemory *mem)
{
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = bytes; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer b = VK_NULL_HANDLE;
    if (vkCreateBuffer(dev, &bi, NULL, &b) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b, &r);
    uint32_t t = UINT32_MAX;
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++)
        if ((r.memoryTypeBits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (mp->memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { t = i; break; }
    if (t == UINT32_MAX) return VK_NULL_HANDLE;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = r.size; ai.memoryTypeIndex = t;
    if (vkAllocateMemory(dev, &ai, NULL, mem) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (vkBindBufferMemory(dev, b, *mem, 0) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (vkMapMemory(dev, *mem, 0, VK_WHOLE_SIZE, 0, map) != VK_SUCCESS) return VK_NULL_HANDLE;
    return b;
}

int main(void) {
    const int W = 64, H = 32;
    const size_t px = (size_t)W * H;
    float *colour = malloc(px * 3 * sizeof(float));
    float *history = malloc(px * 3 * sizeof(float));
    float *noise = malloc(px * 3 * sizeof(float));
    uint16_t *cpu = malloc(px * 16 * sizeof(uint16_t));
    if (!colour || !history || !noise || !cpu) return 1;
    srand(1234);
    for (size_t i = 0; i < px * 3; i++) {
        colour[i] = (float)(rand() % 10000) / 9999.0f;
        history[i] = (float)(rand() % 10000) / 9999.0f;
        noise[i] = (float)(rand() % 20001 - 10000) / 9999.0f;
    }
    int32_t *rows = malloc(sizeof(int32_t) * H), *cols = malloc(sizeof(int32_t) * W);
    for (int y = 0; y < H; y++) rows[y] = y;
    for (int x = 0; x < W; x++) cols[x] = x;
    float controls[5] = { 0.5f, 0.25f, -1.0f, -1.0f, -1.0f };

    nr_features_half(colour, (ptrdiff_t)W * 3, 3, 1, history, (ptrdiff_t)W * 3, 3, 1,
                     rows, cols, (size_t)H, (size_t)W, noise, controls, cpu);
    ok("CPU features built");

    /* Vulkan */
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) { bad("vkCreateInstance", 0); return 1; }
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, NULL);
    if (!n) { bad("no Vulkan device", 0); return 1; }
    VkPhysicalDevice *pds = malloc(n * sizeof *pds);
    vkEnumeratePhysicalDevices(inst, &n, pds);
    VkPhysicalDevice pd = pds[0];
    uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
    VkQueueFamilyProperties *qf = malloc(qn * sizeof *qf);
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf);
    uint32_t qi = UINT32_MAX;
    for (uint32_t i = 0; i < qn && qi == UINT32_MAX; i++) if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) qi = i;
    if (qi == UINT32_MAX) { bad("no compute queue", 0); return 1; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qci.queueFamilyIndex = qi; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    VkDevice dev = VK_NULL_HANDLE;
    if (vkCreateDevice(pd, &dci, NULL, &dev) != VK_SUCCESS) { bad("vkCreateDevice", 0); return 1; }
    VkQueue q = VK_NULL_HANDLE; vkGetDeviceQueue(dev, qi, 0, &q);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);

    void *mc = NULL, *mh = NULL, *mn = NULL, *mo = NULL;
    VkDeviceMemory dc = VK_NULL_HANDLE, dh = VK_NULL_HANDLE, dn = VK_NULL_HANDLE, dobj = VK_NULL_HANDLE;
    VkBuffer bc = make(dev, &mp, px * 3 * 4, &mc, &dc);
    VkBuffer bh = make(dev, &mp, px * 3 * 4, &mh, &dh);
    VkBuffer bn = make(dev, &mp, px * 3 * 4, &mn, &dn);
    VkBuffer bo = make(dev, &mp, px * 32, &mo, &dobj);
    if (!bc || !bh || !bn || !bo) { bad("buffers", 0); return 1; }
    memcpy(mc, colour, px * 3 * 4); memcpy(mh, history, px * 3 * 4); memcpy(mn, noise, px * 3 * 4);
    memset(mo, 0, px * 32);

    /* pipeline from features_gpu.spv */
    FILE *fp = fopen("features_gpu.spv", "rb");
    if (!fp) { bad("features_gpu.spv missing", 0); return 1; }
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint32_t *spv = malloc(sz);
    if (fread(spv, 1, sz, fp) != (size_t)sz) { bad("read spv", 0); return 1; }
    fclose(fp);
    VkShaderModuleCreateInfo smci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smci.codeSize = sz; smci.pCode = spv;
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &smci, NULL, &sm) != VK_SUCCESS) { bad("vkCreateShaderModule", 0); return 1; }
    VkDescriptorSetLayoutBinding binds[4] = { 0 };
    for (int i = 0; i < 4; i++) { binds[i].binding = i; binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; binds[i].descriptorCount = 1; binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
    VkDescriptorSetLayoutCreateInfo dlci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dlci.bindingCount = 4; dlci.pBindings = binds;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    vkCreateDescriptorSetLayout(dev, &dlci, NULL, &dsl);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 40 };
    VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    plci.setLayoutCount = 1; plci.pSetLayouts = &dsl; plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
    VkPipelineLayout pl = VK_NULL_HANDLE;
    vkCreatePipelineLayout(dev, &plci, NULL, &pl);
    VkComputePipelineCreateInfo cpci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cpci.stage.module = sm; cpci.stage.pName = "main";
    cpci.layout = pl;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe) != VK_SUCCESS) { bad("compute pipeline", 0); return 1; }
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpci.maxSets = 1; dpci.poolSizeCount = 1; dpci.pPoolSizes = &ps;
    VkDescriptorPool dp = VK_NULL_HANDLE; vkCreateDescriptorPool(dev, &dpci, NULL, &dp);
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dsai.descriptorPool = dp; dsai.descriptorSetCount = 1; dsai.pSetLayouts = &dsl;
    VkDescriptorSet ds = VK_NULL_HANDLE; vkAllocateDescriptorSets(dev, &dsai, &ds);
    VkDescriptorBufferInfo infos[4];
    VkBuffer bufs[4] = { bc, bh, bn, bo };
    for (int i = 0; i < 4; i++) { infos[i].buffer = bufs[i]; infos[i].offset = 0; infos[i].range = VK_WHOLE_SIZE; }
    VkWriteDescriptorSet wr[4];
    for (int i = 0; i < 4; i++) { memset(&wr[i], 0, sizeof wr[i]); wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = ds; wr[i].dstBinding = i; wr[i].descriptorCount = 1; wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wr[i].pBufferInfo = &infos[i]; }
    vkUpdateDescriptorSets(dev, 4, wr, 0, NULL);
    VkCommandPoolCreateInfo cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    cpi.queueFamilyIndex = qi;
    VkCommandPool cp = VK_NULL_HANDLE; vkCreateCommandPool(dev, &cpi, NULL, &cp);
    VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cbai.commandPool = cp; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE; vkAllocateCommandBuffers(dev, &cbai, &cb);
    VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &cbbi);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    struct { uint32_t w, h; float c[5]; } push = { (uint32_t)W, (uint32_t)H, { 0.5f, 0.25f, -1.0f, -1.0f, -1.0f } };
    vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
    vkCmdDispatch(cb, (uint32_t)((px + 63) / 64), 1, 1);
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    if (vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS || vkQueueWaitIdle(q) != VK_SUCCESS) { bad("dispatch", 0); return 1; }
    ok("GPU features built");

    uint16_t *gpu = (uint16_t *)mo;
    size_t diff = 0, first = 0;
    int have_first = 0;
    for (size_t i = 0; i < px * 16; i++)
        if (gpu[i] != cpu[i]) { if (!have_first) { first = i; have_first = 1; } diff++; }
    if (!diff) { ok("BIT-EXACT: 16 channels x all pixels match the CPU builder"); }
    else {
        printf("  [FAIL] %zu of %zu half values differ, first at %zu (cpu %04x gpu %04x)\n",
               diff, px * 16, first, cpu[first], gpu[first]);
        fails++;
    }
    return fails ? 1 : 0;
}
