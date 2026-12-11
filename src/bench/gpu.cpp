// A real GPU test, when the device has a GPU stack; nothing pretended when it has not.
//
// The CardputerZero's VideoCore IV is driven by Mesa's vc4 driver. Apps on the 320x170 screen do
// not use it (they draw in software into the SPI panel's framebuffer), but it is there: this test
// opens the render node (/dev/dri/renderD*) through GBM, makes an EGL context with no window
// (EGL_KHR_surfaceless_context) and draws a GLES 2 scene into an off-screen framebuffer object.
//
// libEGL, libgbm and libGLESv2 are opened at run time with dlopen: the app does not depend on
// them, links without them, and on a device that lacks any of them (or whose only renderer is a
// software one such as llvmpipe) the test is skipped with the reason, which the result records.
//
// It runs in its own process (`--gpu-test`): a driver crash cannot take the app down, and Mesa's
// memory is gone again when the test ends.
#include "gpu.h"

#include "bench.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace bench {

namespace {

// ---- the few EGL / GBM / GLES 2 names needed, declared here (no headers in the cross sysroot)
using EGLDisplay = void*;
using EGLContext = void*;
using EGLConfig = void*;
using EGLSurface = void*;
using EGLint = int32_t;
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLfloat = float;
using GLbitfield = unsigned int;
using GLboolean = unsigned char;
using GLsizeiptr = long;

constexpr EGLint EGL_NONE = 0x3038, EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES2_BIT = 0x0004, EGL_SURFACE_TYPE = 0x3033,
                 EGL_WINDOW_BIT = 0x0004, EGL_CONTEXT_CLIENT_VERSION = 0x3098, EGL_EXTENSIONS = 0x3055;
constexpr unsigned EGL_OPENGL_ES_API = 0x30A0, EGL_PLATFORM_GBM_KHR = 0x31D7;
constexpr GLenum GL_RENDERER = 0x1F01, GL_FRAMEBUFFER = 0x8D40, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_DEPTH_ATTACHMENT = 0x8D00,
                 GL_RENDERBUFFER = 0x8D41, GL_DEPTH_COMPONENT16 = 0x81A5, GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_TEXTURE_2D = 0x0DE1,
                 GL_RGBA = 0x1908, GL_UNSIGNED_BYTE = 0x1401, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800,
                 GL_NEAREST = 0x2600, GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_COMPILE_STATUS = 0x8B81,
                 GL_LINK_STATUS = 0x8B82, GL_ARRAY_BUFFER = 0x8892, GL_STATIC_DRAW = 0x88E4, GL_FLOAT = 0x1406,
                 GL_TRIANGLES = 0x0004, GL_DEPTH_TEST = 0x0B71, GL_SCISSOR_TEST = 0x0C11;
constexpr GLbitfield GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x0100;

struct Api {
    // gbm
    void* (*gbm_create_device)(int);
    void (*gbm_device_destroy)(void*);
    // egl
    EGLDisplay (*eglGetPlatformDisplay)(unsigned, void*, const intptr_t*);
    EGLDisplay (*eglGetDisplay)(void*);
    unsigned (*eglInitialize)(EGLDisplay, EGLint*, EGLint*);
    unsigned (*eglTerminate)(EGLDisplay);
    unsigned (*eglBindAPI)(unsigned);
    unsigned (*eglChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
    unsigned (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    unsigned (*eglDestroyContext)(EGLDisplay, EGLContext);
    const char* (*eglQueryString)(EGLDisplay, EGLint);
    // gles 2
    const unsigned char* (*glGetString)(GLenum);
    GLenum (*glGetError)();
    void (*glGenFramebuffers)(GLsizei, GLuint*);
    void (*glBindFramebuffer)(GLenum, GLuint);
    void (*glGenTextures)(GLsizei, GLuint*);
    void (*glBindTexture)(GLenum, GLuint);
    void (*glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    void (*glTexParameteri)(GLenum, GLenum, GLint);
    void (*glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void (*glGenRenderbuffers)(GLsizei, GLuint*);
    void (*glBindRenderbuffer)(GLenum, GLuint);
    void (*glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
    void (*glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
    GLenum (*glCheckFramebufferStatus)(GLenum);
    void (*glViewport)(GLint, GLint, GLsizei, GLsizei);
    void (*glScissor)(GLint, GLint, GLsizei, GLsizei);
    void (*glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*glClear)(GLbitfield);
    GLuint (*glCreateShader)(GLenum);
    void (*glShaderSource)(GLuint, GLsizei, const char* const*, const GLint*);
    void (*glCompileShader)(GLuint);
    void (*glGetShaderiv)(GLuint, GLenum, GLint*);
    GLuint (*glCreateProgram)();
    void (*glAttachShader)(GLuint, GLuint);
    void (*glBindAttribLocation)(GLuint, GLuint, const char*);
    void (*glLinkProgram)(GLuint);
    void (*glGetProgramiv)(GLuint, GLenum, GLint*);
    void (*glUseProgram)(GLuint);
    GLint (*glGetUniformLocation)(GLuint, const char*);
    void (*glUniform1f)(GLint, GLfloat);
    void (*glGenBuffers)(GLsizei, GLuint*);
    void (*glBindBuffer)(GLenum, GLuint);
    void (*glBufferData)(GLenum, GLsizeiptr, const void*, GLenum);
    void (*glEnableVertexAttribArray)(GLuint);
    void (*glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void (*glDrawArrays)(GLenum, GLint, GLsizei);
    void (*glEnable)(GLenum);
    void (*glDisable)(GLenum);
    void (*glFinish)();
    void (*glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
};

template <typename T>
bool sym(void* lib, const char* name, T& out, bool required = true) {
    out = reinterpret_cast<T>(dlsym(lib, name));
    return out != nullptr || !required;
}

std::string g_why;
bool load(Api& a) {
    void* gbm = dlopen("libgbm.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!gbm) { g_why = "libgbm.so.1 is not installed"; return false; }
    void* egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!egl) { g_why = "libEGL.so.1 is not installed"; return false; }
    void* gl = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_GLOBAL);
    if (!gl) { g_why = "libGLESv2.so.2 is not installed"; return false; }
    bool ok = sym(gbm, "gbm_create_device", a.gbm_create_device) && sym(gbm, "gbm_device_destroy", a.gbm_device_destroy);
    ok = ok && sym(egl, "eglGetPlatformDisplay", a.eglGetPlatformDisplay, false) && sym(egl, "eglGetDisplay", a.eglGetDisplay);
#define E(n) ok = ok && sym(egl, #n, a.n)
    E(eglInitialize); E(eglTerminate); E(eglBindAPI); E(eglChooseConfig); E(eglCreateContext); E(eglMakeCurrent);
    E(eglDestroyContext); E(eglQueryString);
#undef E
#define G(n) ok = ok && sym(gl, #n, a.n)
    G(glGetString); G(glGetError); G(glGenFramebuffers); G(glBindFramebuffer); G(glGenTextures); G(glBindTexture);
    G(glTexImage2D); G(glTexParameteri); G(glFramebufferTexture2D); G(glGenRenderbuffers); G(glBindRenderbuffer);
    G(glRenderbufferStorage); G(glFramebufferRenderbuffer); G(glCheckFramebufferStatus); G(glViewport); G(glScissor);
    G(glClearColor); G(glClear); G(glCreateShader); G(glShaderSource); G(glCompileShader); G(glGetShaderiv);
    G(glCreateProgram); G(glAttachShader); G(glBindAttribLocation); G(glLinkProgram); G(glGetProgramiv); G(glUseProgram);
    G(glGetUniformLocation); G(glUniform1f); G(glGenBuffers); G(glBindBuffer); G(glBufferData);
    G(glEnableVertexAttribArray); G(glVertexAttribPointer); G(glDrawArrays); G(glEnable); G(glDisable); G(glFinish);
    G(glReadPixels);
#undef G
    if (!ok) g_why = "the EGL / GLES libraries lack a needed function";
    return ok;
}

// The scene: a 16 x 12 field of spinning, lit cubes over a procedural backdrop. One draw call for
// the 6912 cube vertices (the spin is worked out in the vertex shader), one for the backdrop
// (every pixel runs a small fragment program), a depth buffer, 512 x 384 pixels.
constexpr int kW = 512, kH = 384, kCols = 16, kRows = 12;

const char* const kCubeVs =
    "attribute vec3 a_pos; attribute vec3 a_normal; attribute vec3 a_centre;\n"
    "uniform float u_time; varying vec3 v_normal; varying vec3 v_tint;\n"
    "void main() {\n"
    "  float ang = u_time * (0.6 + 0.07 * a_centre.z) + a_centre.x * 3.0 + a_centre.y * 5.0;\n"
    "  float c = cos(ang), s = sin(ang);\n"
    "  mat3 ry = mat3(c, 0.0, -s, 0.0, 1.0, 0.0, s, 0.0, c);\n"
    "  mat3 rx = mat3(1.0, 0.0, 0.0, 0.0, c, s, 0.0, -s, c);\n"
    "  vec3 p = rx * (ry * a_pos);\n"
    "  v_normal = rx * (ry * a_normal);\n"
    "  v_tint = vec3(0.5 + 0.5 * a_centre.x, 0.5 + 0.5 * a_centre.y, 0.6);\n"
    "  gl_Position = vec4(a_centre.x + p.x * 0.045, a_centre.y + p.y * 0.06, p.z * 0.05, 1.0);\n"
    "}\n";
const char* const kCubeFs =
    "precision mediump float; varying vec3 v_normal; varying vec3 v_tint;\n"
    "void main() {\n"
    "  vec3 n = normalize(v_normal);\n"
    "  float d = max(dot(n, normalize(vec3(0.4, 0.6, -0.7))), 0.0);\n"
    "  float sp = pow(max(dot(n, normalize(vec3(0.2, 0.3, -1.0))), 0.0), 16.0);\n"
    "  gl_FragColor = vec4(v_tint * (0.2 + 0.8 * d) + vec3(sp), 1.0);\n"
    "}\n";
const char* const kBackVs =
    "attribute vec3 a_pos; varying vec2 v_uv;\n"
    "void main() { v_uv = a_pos.xy; gl_Position = vec4(a_pos.xy, 0.9, 1.0); }\n";
const char* const kBackFs =
    "precision mediump float; varying vec2 v_uv; uniform float u_time;\n"
    "void main() {\n"
    "  float v = 0.0; vec2 p = v_uv * 3.0;\n"
    "  for (int i = 0; i < 4; i++) { v += sin(p.x + u_time * 0.7 + float(i)) * cos(p.y - u_time * 0.4); p = p * 1.7 + vec2(1.3, 0.7); }\n"
    "  gl_FragColor = vec4(0.10 + 0.05 * v, 0.12, 0.20 + 0.06 * v, 1.0);\n"
    "}\n";
// the check picture: one flat colour, nothing else
const char* const kFlatFs = "precision mediump float; void main() { gl_FragColor = vec4(1.0, 0.5, 0.25, 1.0); }\n";

GLuint program(const Api& a, const char* vs, const char* fs) {
    GLuint ids[2];
    const char* src[2] = {vs, fs};
    const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; ++i) {
        ids[i] = a.glCreateShader(kind[i]);
        a.glShaderSource(ids[i], 1, &src[i], nullptr);
        a.glCompileShader(ids[i]);
        GLint ok = 0;
        a.glGetShaderiv(ids[i], GL_COMPILE_STATUS, &ok);
        if (!ok) return 0;
    }
    const GLuint p = a.glCreateProgram();
    a.glAttachShader(p, ids[0]);
    a.glAttachShader(p, ids[1]);
    a.glBindAttribLocation(p, 0, "a_pos");
    a.glBindAttribLocation(p, 1, "a_normal");
    a.glBindAttribLocation(p, 2, "a_centre");
    a.glLinkProgram(p);
    GLint ok = 0;
    a.glGetProgramiv(p, GL_LINK_STATUS, &ok);
    return ok ? p : 0;
}

bool near(const uint8_t* px, int r, int g, int b) {
    return std::abs(px[0] - r) <= 3 && std::abs(px[1] - g) <= 3 && std::abs(px[2] - b) <= 3;
}

void say(const char* kind, const std::string& text) {
    std::printf("GPU %s %s\n", kind, text.c_str());
    std::fflush(stdout);
}

}  // namespace

int gpu_child_main(double seconds) {
    Api a{};
    if (!load(a)) { say("skip", g_why); return 0; }
    int fd = -1;
    void* gbm = nullptr;
    EGLDisplay dpy = nullptr;
    std::string why = "no DRM render node (/dev/dri/renderD*)";
    for (int n = 128; n < 136 && !dpy; ++n) {
        char path[40];
        std::snprintf(path, sizeof path, "/dev/dri/renderD%d", n);
        fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            if (errno == EACCES) why = std::string("no permission for ") + path + " (render group)";
            continue;
        }
        gbm = a.gbm_create_device(fd);
        if (gbm) {
            dpy = a.eglGetPlatformDisplay ? a.eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr) : a.eglGetDisplay(gbm);
            EGLint major = 0, minor = 0;
            if (dpy && a.eglInitialize(dpy, &major, &minor)) break;
            dpy = nullptr;
            a.gbm_device_destroy(gbm);
            gbm = nullptr;
        }
        why = std::string("EGL could not start on ") + path;
        close(fd);
        fd = -1;
    }
    if (!dpy) { say("skip", why); return 0; }
    const char* ext = a.eglQueryString(dpy, EGL_EXTENSIONS);
    if (!ext || !std::strstr(ext, "EGL_KHR_surfaceless_context")) { say("skip", "EGL cannot draw without a window here"); return 0; }
    a.eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint want[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig cfg = nullptr;
    EGLint count = 0;
    if (!a.eglChooseConfig(dpy, want, &cfg, 1, &count) || count < 1) cfg = nullptr;   // then: no-config context
    const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = a.eglCreateContext(dpy, cfg, nullptr, ctx_attr);
    if (!ctx || !a.eglMakeCurrent(dpy, nullptr, nullptr, ctx)) { say("skip", "no GLES 2 context"); return 0; }
    const char* rend = reinterpret_cast<const char*>(a.glGetString(GL_RENDERER));
    std::string renderer = rend ? rend : "";
    for (char& c : renderer)
        if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) > 126 || c == '"' || c == '\\') c = ' ';
    renderer = renderer.substr(0, 60);
    std::string low = renderer;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("llvmpipe") != std::string::npos || low.find("softpipe") != std::string::npos || low.find("swrast") != std::string::npos ||
        low.find("software") != std::string::npos) {
        say("skip", "only a software renderer here (" + renderer + "): that is the CPU, not a GPU");
        return 0;
    }

    // ---- the off-screen target
    GLuint fbo = 0, tex = 0, depth = 0;
    a.glGenFramebuffers(1, &fbo);
    a.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    a.glGenTextures(1, &tex);
    a.glBindTexture(GL_TEXTURE_2D, tex);
    a.glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA), kW, kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    a.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(GL_NEAREST));
    a.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<GLint>(GL_NEAREST));
    a.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    a.glGenRenderbuffers(1, &depth);
    a.glBindRenderbuffer(GL_RENDERBUFFER, depth);
    a.glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, kW, kH);
    a.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (a.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { say("skip", "no off-screen framebuffer on " + renderer); return 0; }
    a.glViewport(0, 0, kW, kH);

    const GLuint cube = program(a, kCubeVs, kCubeFs), back = program(a, kBackVs, kBackFs), flat = program(a, kBackVs, kFlatFs);
    if (!cube || !back || !flat) { say("fail", "a shader did not compile on " + renderer); return 0; }

    // ---- geometry: pos(3) normal(3) centre(3) per vertex
    static const float face[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    std::vector<float> v;
    for (int row = 0; row < kRows; ++row) {
        for (int col = 0; col < kCols; ++col) {
            const float cx = -1.0f + (col + 0.5f) * 2.0f / kCols, cy = -1.0f + (row + 0.5f) * 2.0f / kRows;
            const float cz = static_cast<float>((row * kCols + col) % 7);
            for (const auto& n : face) {
                // two edge directions of the face
                const float u[3] = {n[1], n[2], n[0]}, w[3] = {n[2], n[0], n[1]};
                static const float quad[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
                for (const auto& q : quad) {
                    for (int k = 0; k < 3; ++k) v.push_back(n[k] + q[0] * u[k] + q[1] * w[k]);
                    v.insert(v.end(), {n[0], n[1], n[2], cx, cy, cz});
                }
            }
        }
    }
    static const float quad_only[] = {-1, -1, 0, 0, 0, 0, 0, 0, 0, 1,  -1, 0, 0, 0, 0, 0, 0, 0, 1,  1, 0, 0, 0, 0, 0, 0, 0,
                                      -1, -1, 0, 0, 0, 0, 0, 0, 0, 1,  1,  0, 0, 0, 0, 0, 0, 0, -1, 1, 0, 0, 0, 0, 0, 0, 0};
    const GLsizei cube_verts = static_cast<GLsizei>(v.size() / 9);
    v.insert(v.end(), std::begin(quad_only), std::end(quad_only));
    GLuint vbo = 0;
    a.glGenBuffers(1, &vbo);
    a.glBindBuffer(GL_ARRAY_BUFFER, vbo);
    a.glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(float)), v.data(), GL_STATIC_DRAW);
    for (GLuint i = 0; i < 3; ++i) {
        a.glEnableVertexAttribArray(i);
        a.glVertexAttribPointer(i, 3, GL_FLOAT, 0, 9 * sizeof(float), reinterpret_cast<const void*>(static_cast<uintptr_t>(i * 3 * sizeof(float))));
    }
    const GLint t_cube = a.glGetUniformLocation(cube, "u_time"), t_back = a.glGetUniformLocation(back, "u_time");

    auto frame = [&](float t) {
        a.glClearColor(0, 0, 0, 1);
        a.glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        a.glEnable(GL_DEPTH_TEST);
        a.glUseProgram(cube);
        a.glUniform1f(t_cube, t);
        a.glDrawArrays(GL_TRIANGLES, 0, cube_verts);
        a.glUseProgram(back);
        a.glUniform1f(t_back, t);
        a.glDrawArrays(GL_TRIANGLES, cube_verts, 6);
        a.glFinish();                    // the frame is done only when the GPU says so
    };

    // ---- is the picture right? a flat-colour quad over a cleared target, read back
    std::vector<uint8_t> px(static_cast<size_t>(kW) * kH * 4);
    a.glDisable(GL_DEPTH_TEST);
    a.glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    a.glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    a.glEnable(GL_SCISSOR_TEST);
    a.glScissor(0, 0, kW / 2, kH);
    a.glUseProgram(flat);
    a.glDrawArrays(GL_TRIANGLES, cube_verts, 6);
    a.glDisable(GL_SCISSOR_TEST);
    a.glFinish();
    a.glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    const uint8_t* left = &px[(static_cast<size_t>(kH / 2) * kW + kW / 4) * 4];
    const uint8_t* right = &px[(static_cast<size_t>(kH / 2) * kW + kW * 3 / 4) * 4];
    if (!near(left, 255, 128, 64) || !near(right, 64, 128, 191)) {
        char b[120];
        std::snprintf(b, sizeof b, "wrong picture (%d,%d,%d / %d,%d,%d) on ", left[0], left[1], left[2], right[0], right[1], right[2]);
        say("fail", b + renderer);
        return 0;
    }

    // ---- the run
    for (int i = 0; i < 3; ++i) frame(0.1f * static_cast<float>(i));       // warm up: shaders compile on first use
    const double t0 = now_s();
    long frames = 0;
    double t1 = t0;
    while (t1 - t0 < seconds) {
        frame(static_cast<float>(frames) * 0.02f);
        ++frames;
        t1 = now_s();
    }
    // the last frame must really hold the scene: many different colours, not one
    a.glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    uint32_t seen[64] = {0};
    int distinct = 0;
    for (size_t i = 0; i < px.size() && distinct < 64; i += 4 * 37) {
        const uint32_t c = (static_cast<uint32_t>(px[i]) << 16) | (static_cast<uint32_t>(px[i + 1]) << 8) | px[i + 2];
        bool had = false;
        for (int k = 0; k < distinct; ++k) had = had || seen[k] == c;
        if (!had) seen[distinct++] = c;
    }
    const bool gl_ok = a.glGetError() == 0;
    a.eglMakeCurrent(dpy, nullptr, nullptr, nullptr);
    a.eglDestroyContext(dpy, ctx);
    a.eglTerminate(dpy);
    a.gbm_device_destroy(gbm);
    close(fd);
    if (distinct < 32 || !gl_ok) { say("fail", "the scene did not draw on " + renderer); return 0; }
    char b[96];
    std::snprintf(b, sizeof b, "fps=%.3f frames=%ld renderer=", static_cast<double>(frames) / (t1 - t0), frames);
    say("ok", b + renderer);
    return 0;
}

bool handle_gpu_child(int argc, char** argv, int& code) {
    if (argc >= 2 && std::strcmp(argv[1], "--gpu-test") == 0) {
        const double secs = argc >= 3 ? std::atof(argv[2]) : 6.0;
        code = gpu_child_main(secs > 0.05 && secs < 60 ? secs : 6.0);
        return true;
    }
    return false;
}

// The app's side: start ourselves again as the GPU child, wait for its one line.
void run_gpu(Result& r, Control& c, double scale) {
    const int spec = spec_index("gpu_fps");
    Metric& m = r.m[static_cast<size_t>(spec)];
    if (c.cancelled()) { m.status = Status::Cancelled; return; }
    c.at(spec, 0);
    auto skip = [&](const std::string& why) {
        m.status = Status::Skipped;
        m.note = why;
        r.ctx.gpu_why = why;
    };
    if (const char* e = std::getenv("OPTIC_BENCH_NO_GPU"); e && *e == '1') { skip("turned off (OPTIC_BENCH_NO_GPU)"); return; }
    const long avail = mem_available_mb();
    if (avail >= 0 && avail < 48) { skip("not enough free memory for the GPU driver"); return; }
    const double secs = kSpecs[spec].seconds * scale;
    char arg[32];
    std::snprintf(arg, sizeof arg, "%.2f", secs);
    int fd[2];
    if (pipe(fd)) { skip("could not start the GPU test"); return; }
    const pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); skip("could not start the GPU test"); return; }
    if (pid == 0) {
        dup2(fd[1], 1);
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        close(fd[0]);
        close(fd[1]);
        execl("/proc/self/exe", "optic-bench", "--gpu-test", arg, static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    const double t0 = now_s(), limit = secs + 25;        // loading Mesa from a card takes a while
    bool killed = false;
    for (;;) {
        if (c.cancelled() || now_s() - t0 > limit) { kill(pid, SIGKILL); killed = true; break; }
        pollfd p{fd[0], POLLIN, 0};
        const int pr = poll(&p, 1, 100);
        c.at(spec, std::min(0.98, (now_s() - t0) / (secs + 2)));
        if (pr < 0 && errno != EINTR) break;
        if (pr <= 0) continue;
        char buf[512];
        const ssize_t n = read(fd[0], buf, sizeof buf);
        if (n <= 0) break;
        out.append(buf, static_cast<size_t>(n));
    }
    close(fd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    if (c.cancelled()) { m.status = Status::Cancelled; return; }
    if (killed) { skip("the GPU test did not answer in time"); return; }
    const size_t at = out.find("GPU ");
    const size_t end = out.find('\n', at == std::string::npos ? 0 : at);
    const std::string line = at == std::string::npos ? "" : out.substr(at + 4, end == std::string::npos ? end : end - at - 4);
    if (line.rfind("ok ", 0) == 0) {
        const size_t f = line.find("fps="), rn = line.find("renderer=");
        m.value = f == std::string::npos ? 0 : std::atof(line.c_str() + f + 4);
        r.ctx.gpu = rn == std::string::npos ? "" : line.substr(rn + 9);
        if (m.value > 0) { m.status = Status::Ok; m.note = r.ctx.gpu; }
        else { m.status = Status::Failed; m.note = "no frames"; }
    } else if (line.rfind("fail ", 0) == 0) {
        m.status = Status::Failed;
        m.note = line.substr(5);
    } else if (line.rfind("skip ", 0) == 0) {
        skip(line.substr(5));
    } else {
        // no line at all: the child died (a driver crash) or is not this program
        skip(WIFSIGNALED(st) ? "the GPU driver crashed" : "the GPU test could not run");
    }
}

}  // namespace bench
