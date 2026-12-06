// vkext: list Vulkan device extensions (and a few properties) for the first device.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

int main(void) {
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    ai.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.pApplicationInfo = &ai;
    VkInstance inst;
    if (vkCreateInstance(&ci, NULL, &inst) != VK_SUCCESS) { printf("instance failed\n"); return 1; }
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst, &n, NULL);
    VkPhysicalDevice *devs = (VkPhysicalDevice *)malloc(sizeof(VkPhysicalDevice) * n);
    vkEnumeratePhysicalDevices(inst, &n, devs);
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devs[i], &p);
        printf("device %u: %s api=%u.%u.%u driver=0x%08x\n", i, p.deviceName,
               VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion),
               p.driverVersion);
        uint32_t ec = 0;
        vkEnumerateDeviceExtensionProperties(devs[i], NULL, &ec, NULL);
        VkExtensionProperties *ex = (VkExtensionProperties *)malloc(sizeof(VkExtensionProperties) * ec);
        vkEnumerateDeviceExtensionProperties(devs[i], NULL, &ec, ex);
        printf("extensions=%u\n", ec);
        for (uint32_t k = 0; k < ec; k++)
            if (strstr(ex[k].extensionName, "float8") || strstr(ex[k].extensionName, "cooperative") ||
                strstr(ex[k].extensionName, "coopmat") || strstr(ex[k].extensionName, "shader_object") ||
                strstr(ex[k].extensionName, "graphics_pipeline_library"))
                printf("  %s (rev %u)\n", ex[k].extensionName, ex[k].specVersion);
        free(ex);
    }
    vkDestroyInstance(inst, NULL);
    return 0;
}
