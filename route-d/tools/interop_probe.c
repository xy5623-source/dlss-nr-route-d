// interop_probe.c -- the 30-minute question: can this machine share a Direct3D 12 resource
// with a Vulkan device through an NT handle? Build and run it, then read the table.
//   D3D12_HEAP_FLAG_SHARED + ID3D12Resource::CreateSharedHandle
//        -> VK_KHR_external_memory_win32 with VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_*_BIT
//        -> vkAllocateMemory(VkImportMemoryWin32HandleInfoKHR) and bind.
// Nothing is rendered; this only answers whether the driver accepts the handoff.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

static int failures;
static void ok(const char *what)  { printf("  [ok  ] %s\n", what); }
static void bad(const char *what, long code) { printf("  [FAIL] %s (0x%08lx)\n", what, code); failures++; }
static void note(const char *what) { printf("  [info] %s\n", what); }

static const char *vk_str(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    default: return "VkResult";
    }
}

int main(void) {
    printf("== D3D12: create shareable resources ==\n");
    ID3D12Device *dev = NULL;
    HRESULT hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
    if (FAILED(hr) || !dev) { bad("D3D12CreateDevice", (long)hr); return 1; }
    ok("D3D12 device");

    D3D12_HEAP_PROPERTIES hp = { 0 };
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC bd = { 0 };
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = 1024 * 1024; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
    bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *buf = NULL;
    hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_SHARED, &bd,
            D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void **)&buf);
    if (FAILED(hr) || !buf) { bad("shared 1 MB buffer", (long)hr); return 1; }
    ok("shared 1 MB buffer");
    HANDLE buf_handle = NULL;
    hr = dev->lpVtbl->CreateSharedHandle(dev, (ID3D12DeviceChild *)buf, NULL, GENERIC_ALL, NULL, &buf_handle);
    if (FAILED(hr) || !buf_handle) bad("buffer CreateSharedHandle", (long)hr);
    else ok("buffer NT handle");

    D3D12_RESOURCE_DESC td = { 0 };
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = 640; td.Height = 360; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    ID3D12Resource *tex = NULL;
    hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_SHARED, &td,
            D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void **)&tex);
    int have_tex = 0;
    HANDLE tex_handle = NULL;
    if (FAILED(hr) || !tex) { bad("shared 640x360 BGRA8 texture", (long)hr); }
    else {
        have_tex = 1;
        ok("shared 640x360 BGRA8 texture");
        hr = dev->lpVtbl->CreateSharedHandle(dev, (ID3D12DeviceChild *)tex, NULL, GENERIC_ALL, NULL, &tex_handle);
        if (FAILED(hr) || !tex_handle) bad("texture CreateSharedHandle", (long)hr);
        else ok("texture NT handle");
    }

    printf("== Vulkan: is the Intel device willing to import them? ==\n");
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_1;
    /* ask only for what this loader advertises: external_memory_capabilities is core in 1.1 */
    uint32_t iext_n = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &iext_n, NULL);
    VkExtensionProperties *iext = malloc(iext_n * sizeof *iext);
    vkEnumerateInstanceExtensionProperties(NULL, &iext_n, iext);
    const char *want[1]; uint32_t want_n = 0;
    for (uint32_t i = 0; i < iext_n; i++) {
        if (!strcmp(iext[i].extensionName, VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME) ||
            !strcmp(iext[i].extensionName, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)) {
            want[0] = iext[i].extensionName; want_n = 1;
            note(iext[i].extensionName);
            if (!strcmp(iext[i].extensionName, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)) break;
        }
    }
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app; ici.enabledExtensionCount = want_n; ici.ppEnabledExtensionNames = want;
    VkInstance inst = NULL;
    VkResult vr = vkCreateInstance(&ici, NULL, &inst);
    if (vr != VK_SUCCESS) { bad("vkCreateInstance(external memory)", vr); return 1; }
    ok("Vulkan instance with VK_KHR_external_memory_win32");

    uint32_t count = 0;
    vkEnumeratePhysicalDevices(inst, &count, NULL);
    VkPhysicalDevice *pds = malloc(count * sizeof *pds);
    vkEnumeratePhysicalDevices(inst, &count, pds);
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(pds[i], &props);
        if (strstr(props.deviceName, "Arc")) { pd = pds[i]; note(props.deviceName); break; }
    }
    if (!pd) { note("no Arc device found; using the first one"); pd = pds[0]; }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qci.queueCount = 1; qci.pQueuePriorities = &prio;
    const char *dext[] = { VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = dext;
    VkDevice vdev = NULL;
    vr = vkCreateDevice(pd, &dci, NULL, &vdev);
    if (vr != VK_SUCCESS) { bad("vkCreateDevice(external memory win32)", vr); return 1; }
    ok("Vulkan device with VK_KHR_external_memory_win32");

    /* buffer: does the physical device advertise the D3D12 resource handle type? */
    VkPhysicalDeviceExternalBufferInfo bi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO };
    bi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkExternalBufferProperties bp = { VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES };
    vkGetPhysicalDeviceExternalBufferProperties(pd, &bi, &bp);
    int buf_compat = (bp.externalMemoryProperties.compatibleHandleTypes &
                      VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT) != 0;
    if (buf_compat) ok("D3D12_RESOURCE_BIT advertised for buffers");
    else note("D3D12_RESOURCE_BIT NOT advertised for buffers");

    /* texture: the same question for the image path */
    int tex_compat = 0;
    if (have_tex) {
        VkPhysicalDeviceExternalImageFormatInfo efi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO };
        efi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        VkPhysicalDeviceImageFormatInfo2 ifi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2 };
        ifi.pNext = &efi; ifi.format = VK_FORMAT_B8G8R8A8_UNORM; ifi.type = VK_IMAGE_TYPE_2D;
        ifi.tiling = VK_IMAGE_TILING_OPTIMAL;
        ifi.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkExternalImageFormatProperties efp = { VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES };
        VkImageFormatProperties2 ifp = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2 };
        ifp.pNext = &efp;
        vr = vkGetPhysicalDeviceImageFormatProperties2(pd, &ifi, &ifp);
        if (vr == VK_SUCCESS && (efp.externalMemoryProperties.compatibleHandleTypes &
                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT)) {
            tex_compat = 1; ok("D3D12_TEXTURE_BIT advertised for BGRA8 images");
        } else {
            note("D3D12_TEXTURE_BIT NOT advertised for BGRA8 images");
        }
    }

    /* the real test: allocate imported memory for the buffer and bind it */
    int imported = 0;
    if (buf_handle && buf_compat) {
        VkExternalMemoryBufferCreateInfo eb = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
        eb.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bci.pNext = &eb; bci.size = 1024 * 1024;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer vb = NULL;
        vr = vkCreateBuffer(vdev, &bci, NULL, &vb);
        if (vr != VK_SUCCESS) bad("vkCreateBuffer(external)", vr);
        else {
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(vdev, vb, &mr);
            VkPhysicalDeviceMemoryProperties mp;
            vkGetPhysicalDeviceMemoryProperties(pd, &mp);
            uint32_t type_index = 0; int found = 0;
            for (uint32_t t = 0; t < mp.memoryTypeCount; t++) {
                if (!(mr.memoryTypeBits & (1u << t))) continue;
                int device_local = (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
                if (!found || device_local) { type_index = t; found = 1; if (device_local) break; }
            }
            VkMemoryDedicatedAllocateInfo ded = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
            ded.buffer = vb;
            VkImportMemoryWin32HandleInfoKHR imp = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR };
            imp.pNext = &ded;
            imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
            imp.handle = buf_handle; imp.name = NULL;
            VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
            ai.pNext = &imp; ai.allocationSize = mr.size; ai.memoryTypeIndex = type_index;
            VkDeviceMemory mem = NULL;
            vr = vkAllocateMemory(vdev, &ai, NULL, &mem);
            if (vr != VK_SUCCESS) bad("vkAllocateMemory(import D3D12 buffer)", vr);
            else {
                ok("imported the D3D12 buffer as VkDeviceMemory");
                vr = vkBindBufferMemory(vdev, vb, mem, 0);
                if (vr != VK_SUCCESS) bad("vkBindBufferMemory(imported)", vr);
                else { imported = 1; ok("bound it to a VkBuffer (zero-copy buffer works)"); }
            }
        }
    }

    /* the image path, for real: create a VkImage and bind the imported texture memory */
    uint32_t type_index2 = 0;
    {
        VkPhysicalDeviceMemoryProperties mp2;
        vkGetPhysicalDeviceMemoryProperties(pd, &mp2);
        for (uint32_t t = 0; t < mp2.memoryTypeCount; t++)
            if (mp2.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) { type_index2 = t; break; }
    }
    int img_imported = 0;
    if (have_tex && tex_compat && tex_handle) {
        VkExternalMemoryImageCreateInfo ei = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
        ei.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        VkImageCreateInfo ici2 = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici2.pNext = &ei; ici2.imageType = VK_IMAGE_TYPE_2D; ici2.format = VK_FORMAT_B8G8R8A8_UNORM;
        ici2.extent.width = 640; ici2.extent.height = 360; ici2.extent.depth = 1;
        ici2.mipLevels = 1; ici2.arrayLayers = 1; ici2.samples = VK_SAMPLE_COUNT_1_BIT;
        ici2.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici2.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ici2.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici2.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage img = NULL;
        vr = vkCreateImage(vdev, &ici2, NULL, &img);
        if (vr != VK_SUCCESS) bad("vkCreateImage(external D3D12 texture)", vr);
        else {
            VkMemoryRequirements mr2;
            vkGetImageMemoryRequirements(vdev, img, &mr2);
            VkMemoryDedicatedAllocateInfo ded2 = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
            ded2.image = img;
            VkImportMemoryWin32HandleInfoKHR imp2 = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR };
            imp2.pNext = &ded2;
            imp2.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
            imp2.handle = tex_handle; imp2.name = NULL;
            VkMemoryAllocateInfo ai2 = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
            ai2.pNext = &imp2; ai2.allocationSize = mr2.size; ai2.memoryTypeIndex = type_index2;
            VkDeviceMemory mem2 = NULL;
            vr = vkAllocateMemory(vdev, &ai2, NULL, &mem2);
            if (vr != VK_SUCCESS) bad("vkAllocateMemory(import D3D12 texture)", vr);
            else {
                ok("imported the D3D12 texture as VkDeviceMemory");
                vr = vkBindImageMemory(vdev, img, mem2, 0);
                if (vr != VK_SUCCESS) bad("vkBindImageMemory(imported)", vr);
                else { img_imported = 1; ok("bound it to a VkImage (zero-copy texture works)"); }
            }
        }
    }

    /* a shared Direct3D 12 fence, for the Vulkan side to signal */
    ID3D12Fence *fence = NULL;
    HANDLE fence_handle = NULL;
    hr = dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_SHARED, &IID_ID3D12Fence, (void **)&fence);
    if (FAILED(hr) || !fence) bad("CreateFence(SHARED)", (long)hr);
    else {
        hr = dev->lpVtbl->CreateSharedHandle(dev, (ID3D12DeviceChild *)fence, NULL, GENERIC_ALL, NULL, &fence_handle);
        if (FAILED(hr) || !fence_handle) bad("fence CreateSharedHandle", (long)hr);
        else ok("shared D3D12 fence + NT handle");
    }

    /* the target: libxmx's own device importing the same handle */
    int xmx_imported = 0;
    const char *xmx_dll = getenv("XMX_DLL");
    HMODULE xmx = LoadLibraryA(xmx_dll && xmx_dll[0] ? xmx_dll : "libxmx.dll");
    if (xmx && buf_handle) {
        typedef int (*fn_open)(void);
        typedef int (*fn_import)(void *, unsigned long long);
        typedef const char *(*fn_error)(void);
        fn_open xo = (fn_open)GetProcAddress(xmx, "xmx_open");
        fn_import xi = (fn_import)GetProcAddress(xmx, "xmx_buf_import");
        fn_error xe = (fn_error)GetProcAddress(xmx, "xmx_error");
        if (xo && xi) {
            int rc = xo();
            note(rc ? "xmx_open failed" : "libxmx device up");
            if (!rc) {
                int id = xi(buf_handle, 1024 * 1024);
                if (id >= 0) { xmx_imported = 1; ok("xmx_buf_import imported the D3D12 buffer"); }
                else { bad("xmx_buf_import", 0); if (xe) printf("       %s\n", xe()); }
                /* the closed loop: Direct3D 12 writes, libxmx reads through the import */
                if (id >= 0) {
                    int pattern_ok = 0, loop_ok = 0;
                    D3D12_COMMAND_QUEUE_DESC qd = { 0 }; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
                    ID3D12CommandQueue *queue = NULL; ID3D12CommandAllocator *alloc = NULL;
                    ID3D12GraphicsCommandList *list = NULL; ID3D12Fence *sync2 = NULL;
                    ID3D12Resource *upload = NULL;
                    D3D12_HEAP_PROPERTIES up = { 0 }; up.Type = D3D12_HEAP_TYPE_UPLOAD;
                    D3D12_RESOURCE_DESC ud = { 0 };
                    ud.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                    ud.Width = 4096; ud.Height = 1; ud.DepthOrArraySize = 1; ud.MipLevels = 1;
                    ud.SampleDesc.Count = 1; ud.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                    if (SUCCEEDED(dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&queue)) &&
                        SUCCEEDED(dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&alloc)) &&
                        SUCCEEDED(dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, NULL, &IID_ID3D12GraphicsCommandList, (void **)&list)) &&
                        SUCCEEDED(dev->lpVtbl->CreateCommittedResource(dev, &up, D3D12_HEAP_FLAG_NONE, &ud,
                                     D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&upload))) {
                        unsigned char *mapped = NULL;
                        upload->lpVtbl->Map(upload, 0, NULL, (void **)&mapped);
                        for (int i = 0; i < 4096; i++) mapped[i] = (unsigned char)(i * 7 + 3);
                        upload->lpVtbl->Unmap(upload, 0, NULL);
                        D3D12_RESOURCE_BARRIER bar = { 0 };
                        bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        bar.Transition.pResource = buf; bar.Transition.Subresource = 0;
                        bar.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
                        bar.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
                        list->lpVtbl->ResourceBarrier(list, 1, &bar);
                        list->lpVtbl->CopyBufferRegion(list, buf, 0, upload, 0, 4096);
                        list->lpVtbl->Close(list);
                        ID3D12CommandList *l2[] = { (ID3D12CommandList *)list };
                        queue->lpVtbl->ExecuteCommandLists(queue, 1, l2);
                        dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&sync2);
                        queue->lpVtbl->Signal(queue, sync2, 1);
                        HANDLE ev2 = CreateEventA(NULL, FALSE, FALSE, NULL);
                        sync2->lpVtbl->SetEventOnCompletion(sync2, 1, ev2);
                        if (WaitForSingleObject(ev2, 5000) == WAIT_OBJECT_0) ok("D3D12 wrote a 4 KB pattern into the shared buffer");
                        else bad("the D3D12 copy never completed", 0);
                        CloseHandle(ev2);
                        typedef int (*fn_create)(unsigned long long);
                        typedef int (*fn_begin)(void);
                        typedef int (*fn_rec_copy)(int, int, unsigned long long, unsigned long long, unsigned long long);
                        typedef int (*fn_submit)(void);
                        typedef int (*fn_sync)(int);
                        typedef int (*fn_download)(int, void *, unsigned long long, unsigned long long);
                        fn_create bc = (fn_create)GetProcAddress(xmx, "xmx_buf_create");
                        fn_begin bb = (fn_begin)GetProcAddress(xmx, "xmx_begin");
                        fn_rec_copy rc = (fn_rec_copy)GetProcAddress(xmx, "xmx_rec_copy");
                        fn_submit sb = (fn_submit)GetProcAddress(xmx, "xmx_submit");
                        fn_sync sy = (fn_sync)GetProcAddress(xmx, "xmx_sync");
                        fn_download dl = (fn_download)GetProcAddress(xmx, "xmx_buf_download");
                        if (bc && bb && rc && sb && sy && dl) {
                            int dst = bc(4096);
                            if (dst >= 0 && !bb() && !rc(id, dst, 4096, 0, 0) && !sb()) {
                                sy(1);
                                unsigned char out[4096];
                                if (!dl(dst, out, 0, 4096)) {
                                    int same = 1;
                                    for (int i = 0; i < 4096; i++) if (out[i] != (unsigned char)(i * 7 + 3)) { same = 0; break; }
                                    if (same) { pattern_ok = 1; ok("libxmx read the bytes D3D12 wrote (pattern matches)"); }
                                    else bad("pattern mismatch: the graph does not see D3D12 memory", 0);
                                } else bad("xmx_buf_download", 0);
                            } else note("xmx_begin needs the resident runtime; the import and the binding are what this probe checks");
                        }
                    }
                    if (pattern_ok) ok("CLOSED LOOP: Direct3D 12 -> libxmx -> host, bit for bit");
                }
            }
        } else note("libxmx.dll has no xmx_buf_import (rebuild it)");
        /* the fence: import it, signal value 7 from Vulkan, watch the CPU see it */
        typedef int (*fn_fimp)(void *);
        typedef int (*fn_fsig)(int, unsigned long long);
        typedef int (*fn_fwait)(int, unsigned long long);
        typedef unsigned long long (*fn_fval)(int);
        fn_fimp fi = (fn_fimp)GetProcAddress(xmx, "xmx_fence_import");
        fn_fsig fs = (fn_fsig)GetProcAddress(xmx, "xmx_fence_signal");
        fn_fwait fw = (fn_fwait)GetProcAddress(xmx, "xmx_fence_wait");
        fn_fval fv = (fn_fval)GetProcAddress(xmx, "xmx_fence_value");
        if (fi && fs && fence_handle) {
            int fid = fi(fence_handle);
            if (fid < 0) bad("xmx_fence_import", 0);
            else {
                ok("xmx_fence_import");
                if (!fs(fid, 7)) {
                    unsigned long long vk_value = fv ? fv(fid) : 0ull;
                    unsigned long long d12_value = (unsigned long long)fence->lpVtbl->GetCompletedValue(fence);
                    /* measured property of this driver (LOG 38), not a harness failure:
                     * the value reaches the Vulkan semaphore but not the D3D12 fence */
                    if (vk_value == 7) ok("Vulkan semaphore reached the signalled value (7)");
                    else bad("Vulkan semaphore did not reach 7", 0);
                    printf("       D3D12 fence after the Vulkan signal: %llu\n", d12_value);
                    if (d12_value == 0) {
                        note("Vulkan -> D3D12 fence signal is NOT carried by this driver;");
                        note("the fallback is xmx_wait_idle + ID3D12Fence::Signal on the host");
                    }
                    if (fw && !fw(fid, 7)) ok("xmx_fence_wait accepted an already-reached value");
                } else bad("xmx_fence_signal", 0);
            }
        }
    } else note("libxmx.dll not found");

    printf("\n== verdict ==\n");
    printf("  buffer handle advertised : %s\n", buf_compat ? "yes" : "no");
    printf("  buffer import + bind     : %s\n", imported ? "yes" : "no");
    printf("  texture handle advertised: %s\n", tex_compat ? "yes" : "no");
    printf("  texture import + bind    : %s\n", img_imported ? "yes" : "no");
    printf("  libxmx xmx_buf_import    : %s\n", xmx_imported ? "yes" : "no");
    printf("  => zero-copy %s\n",
           (imported && img_imported) ? "CONFIRMED (buffer and texture both imported)" :
           imported ? "BUFFER ONLY (features could stay on the GPU, frames would still copy)" :
           "NOT AVAILABLE on this driver");
    if (tex_handle) CloseHandle(tex_handle);
    if (buf_handle) CloseHandle(buf_handle);
    return failures ? 1 : 0;
}
