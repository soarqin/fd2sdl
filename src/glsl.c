/* 宿主缩放滤镜。取 VGA 经 DAC 展开的原始帧，按 libretro 的单遍 GLSL 接口绘制。 */
#include "glsl.h"

#ifdef FD2_DESKTOP_GLSL
#include "settings.h"
#include "vga.h"
#include <SDL3/SDL_opengl.h>
#include <stdlib.h>
#include <string.h>

/* 函数地址随上下文持有，Windows 上也无需额外链接 GL 装载库。 */
#define FD2_GL_FUNCTIONS(X) \
    X(GLenum, GetError, (void)) \
    X(GLuint, CreateShader, (GLenum)) \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    X(void, CompileShader, (GLuint)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, DeleteShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) \
    X(void, AttachShader, (GLuint, GLuint)) \
    X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, UseProgram, (GLuint)) \
    X(GLint, GetAttribLocation, (GLuint, const GLchar *)) \
    X(GLint, GetUniformLocation, (GLuint, const GLchar *)) \
    X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    X(void, Uniform2f, (GLint, GLfloat, GLfloat)) \
    X(void, Uniform1i, (GLint, GLint)) \
    X(void, GenVertexArrays, (GLsizei, GLuint *)) \
    X(void, BindVertexArray, (GLuint)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) \
    X(void, BindBuffer, (GLenum, GLuint)) \
    X(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    X(void, EnableVertexAttribArray, (GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, VertexAttrib4f, (GLuint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, GenTextures, (GLsizei, GLuint *)) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, Clear, (GLbitfield)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))

typedef struct {
#define DECLARE_GL(result, name, args) result (APIENTRY *name) args;
    FD2_GL_FUNCTIONS(DECLARE_GL)
#undef DECLARE_GL
} gl_functions;

struct fd2_glsl {
    SDL_Window *window;
    SDL_GLContext context;
    gl_functions gl;
    int logical_height;
    SDL_RendererLogicalPresentation mode;
    GLint output_size, final_viewport_size, frame_count;
    Uint32 frames;
    Uint32 pixels[VGA_W * VGA_H];
};

static bool load_gl(gl_functions *gl) {
#define LOAD_GL(result, name, args) \
    gl->name = (result (APIENTRY *) args)SDL_GL_GetProcAddress("gl" #name); \
    if (!gl->name) return SDL_SetError("OpenGL function gl%s is unavailable", #name);
    FD2_GL_FUNCTIONS(LOAD_GL)
#undef LOAD_GL
    return true;
}
#undef FD2_GL_FUNCTIONS

static char *load_source(const char *path) {
    enum { MAX_SHADER_BYTES = 1024 * 1024 };
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) return NULL;
    if (info.type != SDL_PATHTYPE_FILE) {
        SDL_SetError("Expected a regular GLSL file");
        return NULL;
    }
    SDL_IOStream *file = SDL_IOFromFile(path, "rb");
    if (!file) return NULL;
    Sint64 bytes = SDL_GetIOSize(file);
    char *source = NULL;
    if (bytes > 0 && bytes <= MAX_SHADER_BYTES) {
        size_t size = (size_t)bytes;
        source = SDL_malloc(size + 1);
        if (source && (SDL_ReadIO(file, source, size) != size || memchr(source, 0, size) ||
                       SDL_ReadIO(file, source + size, 1) != 0 ||
                       SDL_GetIOStatus(file) != SDL_IO_STATUS_EOF)) {
            SDL_free(source);
            source = NULL;
            SDL_SetError("Cannot read GLSL source text");
        }
        if (source) source[size] = 0;
    } else SDL_SetError("Expected a non-empty GLSL file of at most 1 MiB");
    SDL_CloseIO(file);
    return source;
}

static const char *first_token(const char *source) {
    for (;;) {
        source += strspn(source, " \t\r\n\f\v");
        if (!strncmp(source, "//", 2)) source += strcspn(source, "\n");
        else if (!strncmp(source, "/*", 2)) {
            const char *end = strstr(source + 2, "*/");
            if (!end) return source;
            source = end + 2;
        } else return source;
    }
}

static GLuint compile_stage(const gl_functions *gl, GLenum type, const char *source) {
    if (!strncmp(source, "\xef\xbb\xbf", 3)) source += 3;
    const char *body = source;
    const char *version = "#version 150";
    const char *token = first_token(source);
    if (*token == '#') {
        const char *directive = token + 1 + strspn(token + 1, " \t");
        if (!strncmp(directive, "version", 7) && strspn(directive + 7, " \t")) {
            const char *end = token + strcspn(token, "\n");
            const char *digits = directive + 7 + strspn(directive + 7, " \t");
            char *suffix;
            long number = strtol(digits, &suffix, 10);
            suffix += strspn(suffix, " \t\r");
            /* 旧 libretro 源文件可用 __VERSION__ 切到 core 语法。 */
            bool legacy = (number == 110 || number == 120 || number == 130 || number == 140) &&
                          *digits >= '1' && *digits <= '9' && suffix <= end &&
                          (suffix == end || !strncmp(suffix, "//", 2));
            if (!legacy) version = token;
            body = end + (*end == '\n');
        }
    }
    const bool vertex = type == GL_VERTEX_SHADER;
    const char *define = vertex ? "\n#define VERTEX 1\n" : "\n#define FRAGMENT 1\n";
    int line = 1;
    for (const char *at = source; at < body; ++at)
        if (*at == '\n') ++line;
    char line_directive[32];
    SDL_snprintf(line_directive, sizeof(line_directive), "#line %d\n", line);
    const char *parts[] = {version, define, line_directive, body};
    const GLint lengths[] = {(GLint)strcspn(version, "\n"), -1, -1, -1};

    GLuint stage = gl->CreateShader(type);
    if (!stage) {
        SDL_SetError("Cannot create GLSL shader stage");
        return 0;
    }
    gl->ShaderSource(stage, SDL_arraysize(parts), parts, lengths);
    gl->CompileShader(stage);
    GLint ok = GL_FALSE;
    gl->GetShaderiv(stage, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[768] = "";
        gl->GetShaderInfoLog(stage, sizeof(log), NULL, log);
        SDL_SetError("%s shader: %s", vertex ? "vertex" : "fragment", log);
        return 0;
    }
    return stage;
}

static bool check_gl(const gl_functions *gl, const char *action) {
    GLenum error = gl->GetError();
    return error == GL_NO_ERROR || SDL_SetError("%s: OpenGL error 0x%x", action, (unsigned)error);
}

static bool prepare_gl(fd2_glsl *shader, const char *source, bool linear) {
    const gl_functions *gl = &shader->gl;
    GLuint vertex = compile_stage(gl, GL_VERTEX_SHADER, source);
    if (!vertex) return false;
    GLuint fragment = compile_stage(gl, GL_FRAGMENT_SHADER, source);
    if (!fragment) return false;
    GLuint program = gl->CreateProgram();
    if (!program) return SDL_SetError("Cannot create GLSL program");
    gl->AttachShader(program, vertex);
    gl->AttachShader(program, fragment);
    gl->LinkProgram(program);
    gl->DeleteShader(vertex);
    gl->DeleteShader(fragment);
    GLint linked = GL_FALSE;
    gl->GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[768] = "";
        gl->GetProgramInfoLog(program, sizeof(log), NULL, log);
        return SDL_SetError("GLSL link: %s", log);
    }

    /* 上传从画面顶边开始，顶边纹理坐标为 0。 */
    static const GLfloat quad[][4] = {
        {-1, -1, 0, 1}, {1, -1, 1, 1}, {-1, 1, 0, 0}, {1, 1, 1, 0}
    };
    static const GLfloat identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    GLuint vao = 0, buffer = 0, texture = 0;
    gl->GenVertexArrays(1, &vao);
    gl->BindVertexArray(vao);
    gl->GenBuffers(1, &buffer);
    gl->BindBuffer(GL_ARRAY_BUFFER, buffer);
    gl->BufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    const char *const attrs[] = {"VertexCoord", "TexCoord"};
    for (size_t i = 0; i < SDL_arraysize(attrs); ++i) {
        GLint loc = gl->GetAttribLocation(program, attrs[i]);
        if (loc < 0) continue;
        gl->EnableVertexAttribArray((GLuint)loc);
        gl->VertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, sizeof(quad[0]),
                                (const void *)(i * 2 * sizeof(GLfloat)));
    }
    const char *const colors[] = {"Color", "COLOR"};
    for (size_t i = 0; i < SDL_arraysize(colors); ++i) {
        GLint loc = gl->GetAttribLocation(program, colors[i]);
        if (loc >= 0) gl->VertexAttrib4f((GLuint)loc, 1, 1, 1, 1);
    }

    gl->UseProgram(program);
    gl->UniformMatrix4fv(gl->GetUniformLocation(program, "MVPMatrix"), 1, GL_FALSE, identity);
    gl->Uniform2f(gl->GetUniformLocation(program, "InputSize"), VGA_W, VGA_H);
    gl->Uniform2f(gl->GetUniformLocation(program, "TextureSize"), VGA_W, VGA_H);
    gl->Uniform1i(gl->GetUniformLocation(program, "Texture"), 0);
    gl->Uniform1i(gl->GetUniformLocation(program, "FrameDirection"), 1);
    shader->output_size = gl->GetUniformLocation(program, "OutputSize");
    shader->final_viewport_size = gl->GetUniformLocation(program, "FinalViewportSize");
    shader->frame_count = gl->GetUniformLocation(program, "FrameCount");
    gl->Uniform2f(shader->output_size, 1, 1);
    gl->Uniform2f(shader->final_viewport_size, 1, 1);
    gl->Uniform1i(shader->frame_count, 0);

    GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    gl->GenTextures(1, &texture);
    gl->BindTexture(GL_TEXTURE_2D, texture);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VGA_W, VGA_H, 0, GL_BGRA,
                   GL_UNSIGNED_INT_8_8_8_8_REV, NULL);
    gl->ClearColor(0, 0, 0, 1);
    return check_gl(gl, "GLSL setup");
}

fd2_glsl *fd2_glsl_open(SDL_Window **window, const char *title, int logical_height,
                       SDL_WindowFlags flags, SDL_RendererLogicalPresentation mode) {
    const fd2_settings *settings = fd2_get_settings();
    char *source = load_source(settings->shader);
    if (!source) return NULL;
    fd2_glsl *shader = SDL_calloc(1, sizeof(*shader));
    if (!shader) {
        SDL_free(source);
        return NULL;
    }
    shader->logical_height = logical_height;
    shader->mode = mode;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    shader->window = SDL_CreateWindow(title, VGA_W * settings->window_scale,
                                      logical_height * settings->window_scale,
                                      flags | SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (shader->window) shader->context = SDL_GL_CreateContext(shader->window);
    bool ready = shader->context && load_gl(&shader->gl) && prepare_gl(shader, source, settings->filter);
    SDL_free(source);
    if (ready) {
        SDL_GL_SetSwapInterval(0);
        if (SDL_ShowWindow(shader->window)) {
            *window = shader->window;
            SDL_Log("GLSL shader loaded: %s", settings->shader);
            return shader;
        }
    }
    char error[1024];
    SDL_strlcpy(error, SDL_GetError(), sizeof(error));
    SDL_Window *failed = shader->window;
    fd2_glsl_close(shader);
    if (failed) SDL_DestroyWindow(failed);
    SDL_GL_ResetAttributes();
    SDL_SetError("%s", error);
    return NULL;
}

Uint32 *fd2_glsl_pixels(fd2_glsl *shader) {
    return shader->pixels;
}

bool fd2_glsl_present(fd2_glsl *shader) {
    int width, height;
    if (!SDL_GetWindowSizeInPixels(shader->window, &width, &height)) return false;
    if (!width || !height || (SDL_GetWindowFlags(shader->window) & SDL_WINDOW_MINIMIZED)) return true;

    /* 对应 SDL 的整数倍、等比留边和拉伸，尺寸以实际输出像素计。 */
    int dst_w = width, dst_h = height;
    if (shader->mode == SDL_LOGICAL_PRESENTATION_INTEGER_SCALE) {
        int scale = SDL_max(1, SDL_min(width / VGA_W, height / shader->logical_height));
        dst_w = VGA_W * scale;
        dst_h = shader->logical_height * scale;
    } else if (shader->mode == SDL_LOGICAL_PRESENTATION_LETTERBOX) {
        if ((Sint64)width * shader->logical_height < (Sint64)height * VGA_W)
            dst_h = SDL_max(1, (int)((Sint64)width * shader->logical_height / VGA_W));
        else dst_w = SDL_max(1, (int)((Sint64)height * VGA_W / shader->logical_height));
    }
    if (SDL_GL_GetCurrentContext() != shader->context &&
        !SDL_GL_MakeCurrent(shader->window, shader->context)) return false;
    const gl_functions *gl = &shader->gl;
    int top = (height - dst_h) / 2;
    gl->Clear(GL_COLOR_BUFFER_BIT);
    gl->Viewport((width - dst_w) / 2, height - top - dst_h, dst_w, dst_h);
    gl->Uniform2f(shader->output_size, (GLfloat)dst_w, (GLfloat)dst_h);
    gl->Uniform2f(shader->final_viewport_size, (GLfloat)dst_w, (GLfloat)dst_h);
    gl->Uniform1i(shader->frame_count, (GLint)(shader->frames++ & SDL_MAX_SINT32));
    gl->TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VGA_W, VGA_H, GL_BGRA,
                      GL_UNSIGNED_INT_8_8_8_8_REV, shader->pixels);
    gl->DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return check_gl(gl, "GLSL draw") && SDL_GL_SwapWindow(shader->window);
}

void fd2_glsl_close(fd2_glsl *shader) {
    if (!shader) return;
    /* 此上下文独占程序、VAO、缓冲和纹理，销毁上下文时一起释放。 */
    if (shader->context) SDL_GL_DestroyContext(shader->context);
    SDL_free(shader);
}
#endif
