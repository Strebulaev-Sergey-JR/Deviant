/*
 * OpenGL as an old game uses it and as a newer one begins: a fixed-function triangle over a cleared
 * picture, and a shader. What was drawn is read back before it is shown, since the device test's
 * driver cannot show it.
 */
#include "common.h"
#include <GL/gl.h>

typedef unsigned int (APIENTRY *create_shader)(unsigned int);
typedef void (APIENTRY *shader_source)(unsigned int, int, const char *const *, const int *);
typedef void (APIENTRY *one_name)(unsigned int);
typedef unsigned int (APIENTRY *create_program)(void);
typedef void (APIENTRY *two_names)(unsigned int, unsigned int);
typedef void (APIENTRY *get_status)(unsigned int, unsigned int, int *);

static int near_colour(const unsigned char *got, int r, int g, int b)
{
    return abs(got[0] - r) < 8 && abs(got[1] - g) < 8 && abs(got[2] - b) < 8;
}

static void pixel(int x, int y, unsigned char *out)
{
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}

static void triangle(void)
{
    glBegin(GL_TRIANGLES);
    glVertex2f(-0.8f, -0.8f);
    glVertex2f(0.8f, -0.8f);
    glVertex2f(0.0f, 0.8f);
    glEnd();
}

int main(void)
{
    HWND window = CreateWindowA("static", "opengl", WS_POPUP | WS_VISIBLE, 0, 0, 256, 256, 0, 0, 0, 0);
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR wanted = { sizeof wanted, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    unsigned char middle[4], corner[4];
    int format;
    HGLRC context;

    wanted.cDepthBits = 24;
    wanted.cStencilBits = 8;
    format = ChoosePixelFormat(dc, &wanted);
    if (!format || !SetPixelFormat(dc, format, &wanted)) { note("opengl no picture format %lu", GetLastError()); return 1; }
    context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context)) { note("opengl no context %lu", GetLastError()); return 1; }
    note("opengl renderer %s, version %s", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));

    glViewport(0, 0, 256, 256);
    glClearColor(1.0f, 0.6f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0.0f, 1.0f, 0.0f);
    triangle();
    pixel(128, 100, middle);
    pixel(5, 250, corner);
    if (near_colour(middle, 0, 255, 0) && near_colour(corner, 255, 153, 0)) note("opengl fixed picture right");
    else note("opengl fixed picture wrong %d,%d,%d and %d,%d,%d", middle[0], middle[1], middle[2], corner[0], corner[1], corner[2]);

    {
#define LOAD(type, name) type name = (type)(void *)wglGetProcAddress(#name)
        LOAD(create_shader, glCreateShader);
        LOAD(shader_source, glShaderSource);
        LOAD(one_name, glCompileShader);
        LOAD(create_program, glCreateProgram);
        LOAD(two_names, glAttachShader);
        LOAD(one_name, glLinkProgram);
        LOAD(one_name, glUseProgram);
        LOAD(get_status, glGetProgramiv);
        const char *source = "void main() { gl_FragColor = vec4(0.0, 0.0, 1.0, 1.0); }";
        unsigned int shader, program;
        int linked = 0;

        if (!glCreateShader || !glGetProgramiv) { note("opengl has no shaders"); return 1; }
        shader = glCreateShader(0x8B30 /* GL_FRAGMENT_SHADER */);
        glShaderSource(shader, 1, &source, NULL);
        glCompileShader(shader);
        program = glCreateProgram();
        glAttachShader(program, shader);
        glLinkProgram(program);
        glGetProgramiv(program, 0x8B82 /* GL_LINK_STATUS */, &linked);
        glUseProgram(program);
        triangle();
        pixel(128, 100, middle);
        if (linked && near_colour(middle, 0, 0, 255)) note("opengl shader picture right");
        else note("opengl shader picture wrong %d,%d,%d, linked %d", middle[0], middle[1], middle[2], linked);
    }
    SwapBuffers(dc);
    note("opengl done");
    Sleep(30000);
    return 0;
}
