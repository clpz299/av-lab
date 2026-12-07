/*
 * gl_renderer_stub.c —— L3-11 平台脚手架：OpenGL ES 渲染接入骨架
 *
 * 状态：脚手架（含代码骨架，默认不参与构建）。
 *
 * 依赖：OpenGL ES（libGLESv2）+ EGL（libEGL）的导入库与头，
 *   以及一个原生窗口系统（Android = ANativeWindow；桌面 = EGL 本地窗口）。
 *   本机默认环境不含 EGL/GLESv2，因此本文件默认不参与编译；
 *   CMakeLists.txt 用 find_library(EGL) / find_library(GLESv2) 守卫探测，
 *   只有确实找到 EGL/GLESv2 时才会把本文件编入可选目标 player_core_backend。
 *
 * 角色：把 player_core.c 里抽象出的 pc_backend_t.render 函数指针，接到真实的
 *    OpenGL ES 渲染链路上——创建 EGL 上下文 / surface -> 上传 YUV 纹理
 *   （GL_LUMINANCE / GL_LUMINANCE_ALPHA 或 GL_RED/GL_RG）-> 着色器把 YUV 转 RGB
 *   -> eglSwapBuffers()。这是 Android 播放器与桌面 GL 播放器共用的渲染内核。
 *
 * 下面给出「可编译但不接真实调用」的最小骨架与注释；首次接入时按注释补全即可。
 */
#if defined(PLAYER_CORE_BACKEND_ENABLED)

/* 真实开发环境下取消下面注释以启用 GL/EGL 头：
 * #include <EGL/egl.h>
 * #include <GLES2/gl2.h>
 */

#include <stdio.h>
#include <stdint.h>

typedef struct {
    void *egl_display;   /* EGLDisplay */
    void *egl_surface;   /* EGLSurface */
    void *egl_context;   /* EGLContext */
    unsigned texture_y;
    unsigned texture_u;
    unsigned texture_v;
    unsigned program;
    int      width, height;
} gl_renderer_t;

/* 骨架：初始化 EGL 与 GLES2 渲染管线。
 * 真实实现要点（Android）：
 *   eglGetDisplay(EGL_DEFAULT_DISPLAY) -> eglInitialize()
 *   -> 选择 EGLConfig（EGL_OPENGL_ES2_BIT, RGBA8）-> eglCreateWindowSurface()
 *   -> eglCreateContext() -> eglMakeCurrent()
 *   -> glCreateShader/glCreateProgram 编译 YUV->RGB 顶点/片元着色器。
 * 桌面端把 eglCreateWindowSurface 的 native window 换成系统窗口句柄即可，
 * 这正是「跨平台」的抽象点：窗口系统无关，EGL 之上协议一致。 */
int gl_renderer_init(gl_renderer_t *r, void *native_window, int w, int h)
{
    (void)native_window;
    r->width = w;
    r->height = h;
    /* TODO: 补全 EGL/GLES2 初始化；失败返回 -1 */
    return -1;
}

/* 骨架：渲染一帧（pc_backend_t.render 的真实实现）。
 * 真实实现要点：
 *   glTexImage2D 逐平面上传 Y/U/V -> glDrawArrays 全屏四边形
 *   -> 片元着色器做 BT.601/709 YUV->RGB -> eglSwapBuffers()。 */
int gl_renderer_render(void *user, const void *frame)
{
    gl_renderer_t *r = (gl_renderer_t *)user;
    (void)frame;
    /* TODO: 补全纹理上传 + 绘制 + 交换缓冲；成功返回 0 */
    if (!r) return -1;
    return 0;
}

void gl_renderer_shutdown(gl_renderer_t *r)
{
    (void)r;
    /* TODO: 删除纹理/程序 + eglMakeCurrent(EGL_NO_SURFACE...) +
       eglDestroyContext/eglDestroySurface/eglTerminate */
}

#endif /* PLAYER_CORE_BACKEND_ENABLED */
