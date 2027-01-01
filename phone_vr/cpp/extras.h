// The extensions. Part of phone_xr.cpp.
#pragma once
EXPORT XrResult XRAPI_PTR xrInitializeLoaderKHR(const XrLoaderInitInfoBaseHeaderKHR *i) {
    if (i && i->type == XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR) gVm = (JavaVM *) ((const XrLoaderInitInfoAndroidKHR *) i)->applicationVM;
    return XR_SUCCESS;
}
API xrGetOpenGLESGraphicsRequirementsKHR_(XrInstance, XrSystemId, XrGraphicsRequirementsOpenGLESKHR *r) { r->minApiVersionSupported = XR_MAKE_VERSION(3, 0, 0); r->maxApiVersionSupported = XR_MAKE_VERSION(3, 2, 0); return XR_SUCCESS; }
API xrGetVulkanGraphicsRequirementsKHR_(XrInstance, XrSystemId, XrGraphicsRequirementsVulkanKHR *r) { r->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0); r->maxApiVersionSupported = XR_MAKE_VERSION(1, 3, 0); return XR_SUCCESS; }
API xrGetVulkanGraphicsRequirements2KHR_(XrInstance i, XrSystemId s, XrGraphicsRequirementsVulkanKHR *r) { return xrGetVulkanGraphicsRequirementsKHR_(i, s, r); }
API xrGetVulkanInstanceExtensionsKHR_(XrInstance, XrSystemId, uint32_t cap, uint32_t *n, char *b) { return text(cap, n, b, "VK_KHR_surface VK_KHR_android_surface"); }
API xrGetVulkanDeviceExtensionsKHR_(XrInstance, XrSystemId, uint32_t cap, uint32_t *n, char *b) { return text(cap, n, b, "VK_KHR_swapchain"); }
API xrGetVulkanGraphicsDeviceKHR_(XrInstance, XrSystemId, VkInstance i, VkPhysicalDevice *d) { uint32_t n = 1; const VkResult r = vkEnumeratePhysicalDevices(i, &n, d); return r >= 0 && n ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE; }
API xrGetVulkanGraphicsDevice2KHR_(XrInstance i, const XrVulkanGraphicsDeviceGetInfoKHR *g, VkPhysicalDevice *d) { return xrGetVulkanGraphicsDeviceKHR_(i, g->systemId, g->vulkanInstance, d); }
static void with(std::vector<const char *> &v, const char *const *have, uint32_t n, std::initializer_list<const char *> more) {
    v.assign(have, have + n);
    for (auto *m : more) { bool in = false; for (auto *x : v) in |= !strcmp(x, m); if (!in) v.push_back(m); }
}
API xrCreateVulkanInstanceKHR_(XrInstance, const XrVulkanInstanceCreateInfoKHR *c, VkInstance *o, VkResult *r) {
    VkInstanceCreateInfo ci = *c->vulkanCreateInfo; std::vector<const char *> v; with(v, ci.ppEnabledExtensionNames, ci.enabledExtensionCount, {"VK_KHR_surface", "VK_KHR_android_surface"});
    ci.ppEnabledExtensionNames = v.data(); ci.enabledExtensionCount = v.size();
    auto make = (PFN_vkCreateInstance) c->pfnGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
    *r = make ? make(&ci, c->vulkanAllocator, o) : VK_ERROR_INITIALIZATION_FAILED;
    return XR_SUCCESS;
}
API xrCreateVulkanDeviceKHR_(XrInstance, const XrVulkanDeviceCreateInfoKHR *c, VkDevice *o, VkResult *r) {
    VkDeviceCreateInfo ci = *c->vulkanCreateInfo; std::vector<const char *> v; with(v, ci.ppEnabledExtensionNames, ci.enabledExtensionCount, {"VK_KHR_swapchain"});
    ci.ppEnabledExtensionNames = v.data(); ci.enabledExtensionCount = v.size();
    *r = vkCreateDevice(c->vulkanPhysicalDevice, &ci, c->vulkanAllocator, o);
    return XR_SUCCESS;
}
API xrSetAndroidApplicationThreadKHR_(XrSession, XrAndroidThreadTypeKHR, uint32_t) { return XR_SUCCESS; }
API xrConvertTimespecTimeToTimeKHR_(XrInstance, const timespec *t, XrTime *x) { *x = t->tv_sec * 1000000000LL + t->tv_nsec; return XR_SUCCESS; }
API xrConvertTimeToTimespecTimeKHR_(XrInstance, XrTime x, timespec *t) { t->tv_sec = x / 1000000000LL; t->tv_nsec = x % 1000000000LL; return XR_SUCCESS; }
API xrGetVisibilityMaskKHR_(XrSession, XrViewConfigurationType, uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR *m) { m->vertexCountOutput = m->indexCountOutput = 0; return XR_SUCCESS; }     // nothing is hidden
API xrPerfSettingsSetPerformanceLevelEXT_(XrSession, XrPerfSettingsDomainEXT, XrPerfSettingsLevelEXT) { return XR_SUCCESS; }
API xrEnumerateDisplayRefreshRatesFB_(XrSession, uint32_t cap, uint32_t *n, float *o) { std::lock_guard<std::mutex> lk(gIn.mx); return list(cap, n, o, 1, [](float &f, uint32_t) { f = gIn.hz; }); }
API xrGetDisplayRefreshRateFB_(XrSession, float *o) { std::lock_guard<std::mutex> lk(gIn.mx); *o = gIn.hz; return XR_SUCCESS; }
API xrRequestDisplayRefreshRateFB_(XrSession, float) { return XR_SUCCESS; }
API xrEnumerateColorSpacesFB_(XrSession, uint32_t cap, uint32_t *n, XrColorSpaceFB *o) { return list(cap, n, o, 2, [](XrColorSpaceFB &c, uint32_t i) { c = i ? XR_COLOR_SPACE_UNMANAGED_FB : XR_COLOR_SPACE_REC709_FB; }); }
API xrSetColorSpaceFB_(XrSession, XrColorSpaceFB) { return XR_SUCCESS; }
API xrUpdateSwapchainFB_(XrSwapchain, const XrSwapchainStateBaseHeaderFB *) { return XR_SUCCESS; }
API xrGetSwapchainStateFB_(XrSwapchain, XrSwapchainStateBaseHeaderFB *) { return XR_SUCCESS; }
API xrCreateFoveationProfileFB_(XrSession, const XrFoveationProfileCreateInfoFB *, XrFoveationProfileFB *o) { *o = (XrFoveationProfileFB) new int(0); return XR_SUCCESS; }
API xrDestroyFoveationProfileFB_(XrFoveationProfileFB p) { delete (int *) p; return XR_SUCCESS; }
API xrLocateSpaces_(XrSession, const XrSpacesLocateInfo *i, XrSpaceLocations *o) {
    if (o->locationCount != i->spaceCount) return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t k = 0; k < i->spaceCount; k++) { XrSpaceLocation l{XR_TYPE_SPACE_LOCATION}; xrLocateSpace_(i->spaces[k], i->baseSpace, i->time, &l); o->locations[k] = {l.locationFlags, l.pose}; }
    return XR_SUCCESS;
}
#define EXTRAS(X) X(GetOpenGLESGraphicsRequirementsKHR) X(GetVulkanGraphicsRequirementsKHR) X(GetVulkanGraphicsRequirements2KHR) X(GetVulkanInstanceExtensionsKHR) X(GetVulkanDeviceExtensionsKHR) X(GetVulkanGraphicsDeviceKHR) \
    X(GetVulkanGraphicsDevice2KHR) X(CreateVulkanInstanceKHR) X(CreateVulkanDeviceKHR) X(SetAndroidApplicationThreadKHR) X(ConvertTimespecTimeToTimeKHR) X(ConvertTimeToTimespecTimeKHR) X(GetVisibilityMaskKHR) \
    X(PerfSettingsSetPerformanceLevelEXT) X(EnumerateDisplayRefreshRatesFB) X(GetDisplayRefreshRateFB) X(RequestDisplayRefreshRateFB) X(EnumerateColorSpacesFB) X(SetColorSpaceFB) X(UpdateSwapchainFB) X(GetSwapchainStateFB) \
    X(CreateFoveationProfileFB) X(DestroyFoveationProfileFB) X(LocateSpaces)
