// Brings the finished layers to the phone's screen, with OpenGL ES or with Vulkan, whichever the game uses. Part of phone_xr.cpp; gMx is held.
#pragma once
struct Draw { int eye = 0; U u; Swap *sw = nullptr; uint32_t page = 0; };

// ---------------------------------------------------------------- OpenGL ES: a context of its own that shares the game's textures

static struct { EGLConfig cfg = nullptr; EGLContext ctx = EGL_NO_CONTEXT; EGLSurface win = EGL_NO_SURFACE, pb = EGL_NO_SURFACE; GLuint prog[2]{}, vao = 0, ubo = 0, smp = 0; int rev = -1; bool skip = false; } gGl;

struct GlUse {              // our context for a moment, then the game's again
    EGLDisplay d = eglGetCurrentDisplay(); EGLContext c = eglGetCurrentContext(); EGLSurface w = eglGetCurrentSurface(EGL_DRAW), r = eglGetCurrentSurface(EGL_READ); bool ok;
    explicit GlUse(EGLSurface s) { ok = eglMakeCurrent(gSes->dpy, s, s, gGl.ctx); if (!ok) LOGE("eglMakeCurrent: 0x%x", eglGetError()); }
    ~GlUse() { if (c != EGL_NO_CONTEXT) eglMakeCurrent(d, w, r, c); else eglMakeCurrent(gSes->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }
};
static GLuint glProgram(bool pages) {
    const std::string head = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp sampler2DArray;\n";
    const std::string vs = head + "out vec2 vUV;\nvoid main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); vUV = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
    const std::string fs = head + "in vec2 vUV;\nout vec4 o;\nuniform " + (pages ? "sampler2DArray" : "sampler2D") + " tex;\nlayout(std140) uniform B " COMPOSE_BLOCK
        + (pages ? "#define FETCH textureLod(tex, vec3(uv, u.more.x), 0.0)\n" : "#define FETCH textureLod(tex, uv, 0.0)\n") + COMPOSE_BODY;
    const GLuint p = glCreateProgram(); GLint ok = 0; char log[600] = "";
    for (int i = 0; i < 2; i++) {
        const GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); const char *t = (i ? fs : vs).c_str();
        glShaderSource(s, 1, &t, nullptr); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { glGetShaderInfoLog(s, sizeof log, nullptr, log); LOGE("shader %d: %s", i, log); return 0; }
        glAttachShader(p, s); glDeleteShader(s);
    }
    glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glGetProgramInfoLog(p, sizeof log, nullptr, log); LOGE("program: %s", log); return 0; }
    glUniformBlockBinding(p, glGetUniformBlockIndex(p, "B"), 0);
    return p;
}
static bool glStart() {
    const EGLint want[] = {EGL_RENDERABLE_TYPE, 0x40 /* ES3 */, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 0, EGL_NONE};
    EGLConfig c[64]; EGLint n = 0;
    eglChooseConfig(gSes->dpy, want, c, 64, &n);
    if (n < 1) { LOGE("no EGL config"); return false; }
    gGl.cfg = c[0];
    for (int i = 0; i < n; i++) { EGLint r, a; eglGetConfigAttrib(gSes->dpy, c[i], EGL_RED_SIZE, &r); eglGetConfigAttrib(gSes->dpy, c[i], EGL_ALPHA_SIZE, &a); if (r == 8 && a == 8) { gGl.cfg = c[i]; break; } }
    const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    gGl.ctx = eglCreateContext(gSes->dpy, gGl.cfg, gSes->appCtx, ca);
    if (gGl.ctx == EGL_NO_CONTEXT) { LOGE("eglCreateContext: 0x%x", eglGetError()); return false; }
    gGl.pb = eglCreatePbufferSurface(gSes->dpy, gGl.cfg, pa);
    GlUse use(gGl.pb);
    if (!use.ok) return false;
    const char *ext = (const char *) glGetString(GL_EXTENSIONS);
    gGl.skip = ext && strstr(ext, "GL_EXT_texture_sRGB_decode");
    gGl.prog[0] = glProgram(false); gGl.prog[1] = glProgram(true);
    glGenVertexArrays(1, &gGl.vao); glGenBuffers(1, &gGl.ubo); glGenSamplers(1, &gGl.smp);
    glSamplerParameteri(gGl.smp, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glSamplerParameteri(gGl.smp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(gGl.smp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glSamplerParameteri(gGl.smp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (gGl.skip) glSamplerParameteri(gGl.smp, 0x8A48 /* TEXTURE_SRGB_DECODE */, 0x8A4A /* SKIP_DECODE */);
    return gGl.prog[0] && gGl.prog[1];
}
static void glDrop() { if (gGl.win != EGL_NO_SURFACE) { eglDestroySurface(gSes->dpy, gGl.win); gGl.win = EGL_NO_SURFACE; } }
static void glStop() { glDrop(); if (gGl.pb != EGL_NO_SURFACE) eglDestroySurface(gSes->dpy, gGl.pb); if (gGl.ctx != EGL_NO_CONTEXT) eglDestroyContext(gSes->dpy, gGl.ctx); gGl = {}; }
static bool glImages(Swap &s, int count) {
    GlUse use(gGl.pb);
    if (!use.ok) return false;
    while (glGetError()) { }
    const GLenum f = (GLenum) s.fmt;
    s.depth = f == GL_DEPTH24_STENCIL8 || f == GL_DEPTH_COMPONENT24 || f == GL_DEPTH_COMPONENT16 || f == GL_DEPTH_COMPONENT32F || f == GL_DEPTH32F_STENCIL8;
    s.linear = f == GL_RGBA16F || (f == GL_SRGB8_ALPHA8 && !gGl.skip);
    s.gl.resize(count); glGenTextures(count, s.gl.data());
    const GLenum t = s.layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    for (GLuint x : s.gl) {
        glBindTexture(t, x);
        if (s.layers > 1) glTexStorage3D(t, s.mips, f, s.w, s.h, s.layers); else glTexStorage2D(t, s.mips, f, s.w, s.h);
        glTexParameteri(t, GL_TEXTURE_MIN_FILTER, s.depth ? GL_NEAREST : GL_LINEAR); glTexParameteri(t, GL_TEXTURE_MAG_FILTER, s.depth ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(t, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(t, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(t, 0);
    const GLenum e = glGetError();
    glFinish();
    if (e) { LOGE("texture 0x%x: 0x%x", f, e); glDeleteTextures(count, s.gl.data()); return false; }
    return true;
}
static void glFree(Swap &s) { GlUse use(gGl.pb); if (use.ok) glDeleteTextures(s.gl.size(), s.gl.data()); }
static void glShow(const std::vector<Draw> &draws, int eyes) {
    if (gGl.win == EGL_NO_SURFACE) {
        if (gGl.rev == gWinRev) return;             // did not work on this one: wait for the next
        gGl.rev = gWinRev;
        EGLint vis = 0; eglGetConfigAttrib(gSes->dpy, gGl.cfg, EGL_NATIVE_VISUAL_ID, &vis);
        ANativeWindow_setBuffersGeometry(gWin, 0, 0, vis);
        gGl.win = eglCreateWindowSurface(gSes->dpy, gGl.cfg, gWin, nullptr);
        if (gGl.win == EGL_NO_SURFACE) { LOGE("eglCreateWindowSurface: 0x%x", eglGetError()); return; }
        GlUse use(gGl.win); eglSwapInterval(gSes->dpy, 0);          // the pace comes from xrWaitFrame
        gGl.rev = -1;
    }
    GLsync done = nullptr;
    if (eglGetCurrentContext() != EGL_NO_CONTEXT) { done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); glFlush(); }
    {
        GlUse use(gGl.win);
        if (!use.ok) { glDrop(); return; }
        if (done) { glWaitSync(done, 0, GL_TIMEOUT_IGNORED); glDeleteSync(done); }
        EGLint w = 0, h = 0; eglQuerySurface(gSes->dpy, gGl.win, EGL_WIDTH, &w); eglQuerySurface(gSes->dpy, gGl.win, EGL_HEIGHT, &h);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, w, h); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
        glBindVertexArray(gGl.vao); glBindSampler(0, gGl.smp); glActiveTexture(GL_TEXTURE0);
        glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        for (auto &d : draws) {
            const bool pages = d.sw->layers > 1;
            if (eyes == 2) glViewport(d.eye * (w / 2), 0, w / 2, h);
            glUseProgram(gGl.prog[pages]);
            glBindTexture(pages ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D, d.sw->gl[d.sw->shown]);
            glBindBuffer(GL_UNIFORM_BUFFER, gGl.ubo); glBufferData(GL_UNIFORM_BUFFER, sizeof(U), &d.u, GL_STREAM_DRAW); glBindBufferBase(GL_UNIFORM_BUFFER, 0, gGl.ubo);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        if (!eglSwapBuffers(gSes->dpy, gGl.win)) { LOGE("eglSwapBuffers: 0x%x", eglGetError()); eglMakeCurrent(gSes->dpy, gGl.pb, gGl.pb, gGl.ctx); glDrop(); }
    }
}

// ---------------------------------------------------------------- Vulkan: on the game's own device and queue

static const int VF = 3, VDRAWS = 48;
static struct {
    VkSurfaceKHR surf = VK_NULL_HANDLE; VkSwapchainKHR sc = VK_NULL_HANDLE; VkExtent2D ext{}; VkFormat fmt = VK_FORMAT_UNDEFINED; int rev = -1; bool stale = false;
    std::vector<VkImageView> views; std::vector<VkFramebuffer> fbs; std::vector<VkSemaphore> ready;
    VkRenderPass rp = VK_NULL_HANDLE; VkPipeline pipe = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE; VkDescriptorSetLayout dl = VK_NULL_HANDLE; VkSampler smp = VK_NULL_HANDLE; VkCommandPool pool = VK_NULL_HANDLE;
    struct Slot { VkCommandBuffer cb; VkFence fence; VkSemaphore got; VkDescriptorPool dp; VkBuffer buf; VkDeviceMemory mem; uint8_t *map; } slot[VF]{};
    int cur = 0;
} gVk;
#define VK(x) do { const VkResult r_ = (x); if (r_ < 0) { LOGE("%s:%d Vulkan %d", __func__, __LINE__, r_); return false; } } while (0)

static uint32_t vkMemType(uint32_t bits, VkMemoryPropertyFlags f) {
    VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(gSes->vp, &m);
    for (uint32_t i = 0; i < m.memoryTypeCount; i++) if (bits & (1u << i) && (m.memoryTypes[i].propertyFlags & f) == f) return i;
    for (uint32_t i = 0; i < m.memoryTypeCount; i++) if (bits & (1u << i)) return i;
    return 0;
}
static bool vkStart() {
    VkDevice d = gSes->vd;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; si.maxLod = 0;
    VK(vkCreateSampler(d, &si, nullptr, &gVk.smp));
    const VkDescriptorSetLayoutBinding b[] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 2; li.pBindings = b;
    VK(vkCreateDescriptorSetLayout(d, &li, nullptr, &gVk.dl));
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pi.setLayoutCount = 1; pi.pSetLayouts = &gVk.dl;
    VK(vkCreatePipelineLayout(d, &pi, nullptr, &gVk.pl));
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; ci.queueFamilyIndex = gSes->qf;
    VK(vkCreateCommandPool(d, &ci, nullptr, &gVk.pool));
    for (auto &s : gVk.slot) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = gVk.pool; ai.commandBufferCount = 1;
        VK(vkAllocateCommandBuffers(d, &ai, &s.cb));
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fi.flags = VK_FENCE_CREATE_SIGNALED_BIT; VK(vkCreateFence(d, &fi, nullptr, &s.fence));
        VkSemaphoreCreateInfo xi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VK(vkCreateSemaphore(d, &xi, nullptr, &s.got));
        const VkDescriptorPoolSize ps[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VDRAWS}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VDRAWS}};
        VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = VDRAWS; di.poolSizeCount = 2; di.pPoolSizes = ps; VK(vkCreateDescriptorPool(d, &di, nullptr, &s.dp));
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = 256 * VDRAWS; bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; VK(vkCreateBuffer(d, &bi, nullptr, &s.buf));
        VkMemoryRequirements mr; vkGetBufferMemoryRequirements(d, s.buf, &mr);
        VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = mr.size; mi.memoryTypeIndex = vkMemType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK(vkAllocateMemory(d, &mi, nullptr, &s.mem)); VK(vkBindBufferMemory(d, s.buf, s.mem, 0)); VK(vkMapMemory(d, s.mem, 0, VK_WHOLE_SIZE, 0, (void **) &s.map));
    }
    return true;
}
static void vkIdle() { VkFence f[VF]; int n = 0; for (auto &s : gVk.slot) if (s.fence) f[n++] = s.fence; if (n) vkWaitForFences(gSes->vd, n, f, VK_TRUE, 1000000000ull); }
static void vkDropChain() {
    VkDevice d = gSes->vd;
    vkIdle();
    for (auto x : gVk.fbs) vkDestroyFramebuffer(d, x, nullptr);
    for (auto x : gVk.views) vkDestroyImageView(d, x, nullptr);
    for (auto x : gVk.ready) vkDestroySemaphore(d, x, nullptr);
    gVk.fbs.clear(); gVk.views.clear(); gVk.ready.clear();
    if (gVk.sc) vkDestroySwapchainKHR(d, gVk.sc, nullptr);
    gVk.sc = VK_NULL_HANDLE;
}
static void vkDrop() { vkDropChain(); if (gVk.surf) vkDestroySurfaceKHR(gSes->vi, gVk.surf, nullptr); gVk.surf = VK_NULL_HANDLE; }
static void vkStop() {
    VkDevice d = gSes->vd;
    vkDrop();
    for (auto &s : gVk.slot) { if (s.fence) vkDestroyFence(d, s.fence, nullptr); if (s.got) vkDestroySemaphore(d, s.got, nullptr); if (s.dp) vkDestroyDescriptorPool(d, s.dp, nullptr); if (s.buf) vkDestroyBuffer(d, s.buf, nullptr); if (s.mem) vkFreeMemory(d, s.mem, nullptr); }
    if (gVk.pipe) vkDestroyPipeline(d, gVk.pipe, nullptr); if (gVk.rp) vkDestroyRenderPass(d, gVk.rp, nullptr); if (gVk.pl) vkDestroyPipelineLayout(d, gVk.pl, nullptr);
    if (gVk.dl) vkDestroyDescriptorSetLayout(d, gVk.dl, nullptr); if (gVk.smp) vkDestroySampler(d, gVk.smp, nullptr); if (gVk.pool) vkDestroyCommandPool(d, gVk.pool, nullptr);
    gVk = {};
}
static bool vkPipe() {              // for the colour format of the screen
    VkDevice d = gSes->vd;
    if (gVk.pipe) vkDestroyPipeline(d, gVk.pipe, nullptr);
    if (gVk.rp) vkDestroyRenderPass(d, gVk.rp, nullptr);
    gVk.pipe = VK_NULL_HANDLE; gVk.rp = VK_NULL_HANDLE;
    VkAttachmentDescription a{}; a.format = gVk.fmt; a.samples = VK_SAMPLE_COUNT_1_BIT; a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE; a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; a.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkAttachmentReference ar{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{}; sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = 1; sp.pColorAttachments = &ar;
    VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; ri.attachmentCount = 1; ri.pAttachments = &a; ri.subpassCount = 1; ri.pSubpasses = &sp; ri.dependencyCount = 1; ri.pDependencies = &dep;
    VK(vkCreateRenderPass(d, &ri, nullptr, &gVk.rp));
    VkShaderModule m[2]; VkPipelineShaderStageCreateInfo st[2]{};
    for (int i = 0; i < 2; i++) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = i ? sizeof COMPOSE_FRAG : sizeof COMPOSE_VERT; mi.pCode = i ? COMPOSE_FRAG : COMPOSE_VERT;
        VK(vkCreateShaderModule(d, &mi, nullptr, &m[i]));
        st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT; st[i].module = m[i]; st[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba{VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xF};
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &ba;
    const VkDynamicState dy[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dy;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; gi.stageCount = 2; gi.pStages = st; gi.pVertexInputState = &vi; gi.pInputAssemblyState = &ia; gi.pViewportState = &vp; gi.pRasterizationState = &rs; gi.pMultisampleState = &ms; gi.pColorBlendState = &cb; gi.pDynamicState = &ds; gi.layout = gVk.pl; gi.renderPass = gVk.rp;
    const VkResult r = vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gi, nullptr, &gVk.pipe);
    for (auto x : m) vkDestroyShaderModule(d, x, nullptr);
    VK(r);
    return true;
}
static bool vkChain() {
    VkDevice d = gSes->vd;
    if (!gVk.surf) {
        VkAndroidSurfaceCreateInfoKHR ai{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR}; ai.window = gWin;
        VK(vkCreateAndroidSurfaceKHR(gSes->vi, &ai, nullptr, &gVk.surf));
        VkBool32 ok = VK_FALSE; vkGetPhysicalDeviceSurfaceSupportKHR(gSes->vp, gSes->qf, gVk.surf, &ok);
        if (!ok) { LOGE("this queue cannot show pictures"); return false; }
    }
    VkSurfaceCapabilitiesKHR cap; VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gSes->vp, gVk.surf, &cap));
    uint32_t n = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(gSes->vp, gVk.surf, &n, nullptr); std::vector<VkSurfaceFormatKHR> f(n); vkGetPhysicalDeviceSurfaceFormatsKHR(gSes->vp, gVk.surf, &n, f.data());
    if (!n) return false;
    VkSurfaceFormatKHR pick = f[0]; for (auto &x : f) if (x.format == VK_FORMAT_R8G8B8A8_UNORM || x.format == VK_FORMAT_B8G8R8A8_UNORM) { pick = x; break; }
    vkGetPhysicalDeviceSurfacePresentModesKHR(gSes->vp, gVk.surf, &n, nullptr); std::vector<VkPresentModeKHR> pm(n); vkGetPhysicalDeviceSurfacePresentModesKHR(gSes->vp, gVk.surf, &n, pm.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR; for (auto x : pm) if (x == VK_PRESENT_MODE_MAILBOX_KHR) mode = x;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = gVk.surf; ci.minImageCount = std::max(3u, cap.minImageCount + 1); if (cap.maxImageCount) ci.minImageCount = std::min(ci.minImageCount, cap.maxImageCount);
    ci.imageFormat = pick.format; ci.imageColorSpace = pick.colorSpace;
    ci.imageExtent = cap.currentExtent.width != ~0u ? cap.currentExtent : VkExtent2D{(uint32_t) ANativeWindow_getWidth(gWin), (uint32_t) ANativeWindow_getHeight(gWin)};
    ci.imageArrayLayers = 1; ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.preTransform = cap.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : cap.currentTransform;         // Android turns the picture itself
    ci.compositeAlpha = cap.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    ci.presentMode = mode; ci.clipped = VK_TRUE;
    VK(vkCreateSwapchainKHR(d, &ci, nullptr, &gVk.sc));
    gVk.ext = ci.imageExtent;
    if (gVk.fmt != pick.format) { gVk.fmt = pick.format; if (!vkPipe()) return false; }
    vkGetSwapchainImagesKHR(d, gVk.sc, &n, nullptr); std::vector<VkImage> im(n); vkGetSwapchainImagesKHR(d, gVk.sc, &n, im.data());
    for (auto x : im) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = x; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = gVk.fmt; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v; VK(vkCreateImageView(d, &vi, nullptr, &v)); gVk.views.push_back(v);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; fi.renderPass = gVk.rp; fi.attachmentCount = 1; fi.pAttachments = &gVk.views.back(); fi.width = gVk.ext.width; fi.height = gVk.ext.height; fi.layers = 1;
        VkFramebuffer fb; VK(vkCreateFramebuffer(d, &fi, nullptr, &fb)); gVk.fbs.push_back(fb);
        VkSemaphoreCreateInfo xi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VkSemaphore s; VK(vkCreateSemaphore(d, &xi, nullptr, &s)); gVk.ready.push_back(s);
    }
    gVk.stale = false;
    LOGI("screen %ux%u, %u pictures, mode %d", gVk.ext.width, gVk.ext.height, n, mode);
    return true;
}
static VkImageMemoryBarrier vkTurn(VkImage i, VkImageLayout a, VkImageLayout b, VkAccessFlags from, VkAccessFlags to, VkImageAspectFlags asp, uint32_t mips, uint32_t layers) {
    VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; m.image = i; m.oldLayout = a; m.newLayout = b; m.srcAccessMask = from; m.dstAccessMask = to; m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.subresourceRange = {asp, 0, mips, 0, layers};
    return m;
}
static bool vkImages(Swap &s, const XrSwapchainCreateInfo *ci, int count) {
    VkDevice d = gSes->vd; const VkFormat f = (VkFormat) s.fmt;
    s.depth = f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
    s.linear = f == VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkFormat raw = f == VK_FORMAT_R8G8B8A8_SRGB ? VK_FORMAT_R8G8B8A8_UNORM : f;
    VkImageUsageFlags use = s.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT) use |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) use |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) use |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_INPUT_ATTACHMENT_BIT_KHR) use |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    const VkImageAspectFlags asp = !s.depth ? VK_IMAGE_ASPECT_COLOR_BIT : f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    VkCommandBuffer cb; VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = gVk.pool; ca.commandBufferCount = 1; VK(vkAllocateCommandBuffers(d, &ca, &cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; vkBeginCommandBuffer(cb, &bi);
    for (int k = 0; k < count; k++) {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.flags = !s.depth ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = f; ii.extent = {s.w, s.h, 1}; ii.mipLevels = s.mips; ii.arrayLayers = s.layers; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = use;
        VkImage im; VK(vkCreateImage(d, &ii, nullptr, &im)); s.img.push_back(im);
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(d, im, &mr);
        VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = mr.size; mi.memoryTypeIndex = vkMemType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory me; VK(vkAllocateMemory(d, &mi, nullptr, &me)); s.mem.push_back(me); VK(vkBindImageMemory(d, im, me, 0));
        s.view.emplace_back();
        if (!s.depth) for (uint32_t l = 0; l < s.layers; l++) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = raw; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, l, 1};
            VkImageViewUsageCreateInfo vu{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO}; vu.usage = VK_IMAGE_USAGE_SAMPLED_BIT; vi.pNext = &vu;
            VkImageView v; VK(vkCreateImageView(d, &vi, nullptr, &v)); s.view.back().push_back(v);
        }
        const auto m = vkTurn(im, VK_IMAGE_LAYOUT_UNDEFINED, s.depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, 0, asp, s.mips, s.layers);
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
    }
    vkEndCommandBuffer(cb);
    VkFence done; VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VK(vkCreateFence(d, &fi, nullptr, &done));
    VkSubmitInfo su{VK_STRUCTURE_TYPE_SUBMIT_INFO}; su.commandBufferCount = 1; su.pCommandBuffers = &cb; VK(vkQueueSubmit(gSes->vq, 1, &su, done));
    vkWaitForFences(d, 1, &done, VK_TRUE, 1000000000ull); vkDestroyFence(d, done, nullptr); vkFreeCommandBuffers(d, gVk.pool, 1, &cb);
    return true;
}
static void vkFree(Swap &s) {
    vkIdle();
    for (auto &l : s.view) for (auto v : l) vkDestroyImageView(gSes->vd, v, nullptr);
    for (auto i : s.img) vkDestroyImage(gSes->vd, i, nullptr);
    for (auto m : s.mem) vkFreeMemory(gSes->vd, m, nullptr);
}
static bool vkShow(const std::vector<Draw> &draws, int eyes) {
    VkDevice d = gSes->vd;
    if (gVk.sc && gVk.stale) vkDropChain();
    if (!gVk.sc) { if (gVk.rev == gWinRev) return false; if (!vkChain()) { gVk.rev = gWinRev; return false; } }
    auto &s = gVk.slot[gVk.cur];
    if (vkWaitForFences(d, 1, &s.fence, VK_TRUE, 500000000ull) != VK_SUCCESS) return false;
    uint32_t k; VkResult r = vkAcquireNextImageKHR(d, gVk.sc, 200000000ull, s.got, VK_NULL_HANDLE, &k);
    if (r < 0) { gVk.stale = true; return false; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return false;
    gVk.cur = (gVk.cur + 1) % VF;
    vkResetFences(d, 1, &s.fence); vkResetDescriptorPool(d, s.dp, 0); vkResetCommandBuffer(s.cb, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; vkBeginCommandBuffer(s.cb, &bi);
    std::set<VkImage> used; std::vector<VkImageMemoryBarrier> in, out;
    for (auto &x : draws) { const VkImage i = x.sw->img[x.sw->shown]; if (!used.insert(i).second) continue;
        in.push_back(vkTurn(i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT, x.sw->mips, x.sw->layers));
        out.push_back(vkTurn(i, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT, x.sw->mips, x.sw->layers)); }
    if (!in.empty()) vkCmdPipelineBarrier(s.cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, in.size(), in.data());
    VkClearValue cv{}; cv.color.float32[3] = 1.f;
    VkRenderPassBeginInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; ri.renderPass = gVk.rp; ri.framebuffer = gVk.fbs[k]; ri.renderArea = {{0, 0}, gVk.ext}; ri.clearValueCount = 1; ri.pClearValues = &cv;
    vkCmdBeginRenderPass(s.cb, &ri, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(s.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, gVk.pipe);
    int n = 0;
    for (auto &x : draws) {
        if (n >= VDRAWS) break;
        const uint32_t w = eyes == 2 ? gVk.ext.width / 2 : gVk.ext.width;
        const VkViewport v{(float) (x.eye * w), 0, (float) w, (float) gVk.ext.height, 0, 1}; const VkRect2D sc{{(int32_t) (x.eye * w), 0}, {w, gVk.ext.height}};
        vkCmdSetViewport(s.cb, 0, 1, &v); vkCmdSetScissor(s.cb, 0, 1, &sc);
        VkDescriptorSet set; VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = s.dp; ai.descriptorSetCount = 1; ai.pSetLayouts = &gVk.dl;
        if (vkAllocateDescriptorSets(d, &ai, &set) != VK_SUCCESS) break;
        memcpy(s.map + 256 * n, &x.u, sizeof(U));
        const VkDescriptorBufferInfo bu{s.buf, (VkDeviceSize) (256 * n), sizeof(U)}; const VkDescriptorImageInfo ii{gVk.smp, x.sw->view[x.sw->shown][x.page], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet wr[2]{}; for (int i = 0; i < 2; i++) { wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = set; wr[i].dstBinding = i; wr[i].descriptorCount = 1; }
        wr[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; wr[0].pBufferInfo = &bu; wr[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr[1].pImageInfo = &ii;
        vkUpdateDescriptorSets(d, 2, wr, 0, nullptr);
        vkCmdBindDescriptorSets(s.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, gVk.pl, 0, 1, &set, 0, nullptr);
        vkCmdDraw(s.cb, 3, 1, 0, 0);
        n++;
    }
    vkCmdEndRenderPass(s.cb);
    if (!out.empty()) vkCmdPipelineBarrier(s.cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, out.size(), out.data());
    vkEndCommandBuffer(s.cb);
    const VkPipelineStageFlags at = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo su{VK_STRUCTURE_TYPE_SUBMIT_INFO}; su.waitSemaphoreCount = 1; su.pWaitSemaphores = &s.got; su.pWaitDstStageMask = &at; su.commandBufferCount = 1; su.pCommandBuffers = &s.cb; su.signalSemaphoreCount = 1; su.pSignalSemaphores = &gVk.ready[k];
    VK(vkQueueSubmit(gSes->vq, 1, &su, s.fence));
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &gVk.ready[k]; pi.swapchainCount = 1; pi.pSwapchains = &gVk.sc; pi.pImageIndices = &k;
    if (vkQueuePresentKHR(gSes->vq, &pi) < 0) gVk.stale = true;
    return true;
}
static void dropScreen() { if (gSes) { if (gSes->vk) vkDrop(); else glDrop(); } gGl.rev = gVk.rev = -1; }
