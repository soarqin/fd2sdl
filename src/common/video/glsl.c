/* 宿主缩放滤镜。向 GLSL 提供 VGA 帧、历史帧和可选的 cnc-ddraw .pass1。 */
#include "glsl.h"

#ifdef FD2_DESKTOP_GLSL
#include "vga_core.h"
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
    X(void, DeleteProgram, (GLuint)) \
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
    X(void, ActiveTexture, (GLenum)) \
    X(void, GenTextures, (GLsizei, GLuint *)) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, Clear, (GLbitfield)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))

typedef struct {
#define DECLARE_GL(result, name, args) result (APIENTRY *name) args;
    FD2_GL_FUNCTIONS(DECLARE_GL)
#undef DECLARE_GL
} gl_functions;

enum { HISTORY_FRAMES = 7, HISTORY_UNIT = 2 };

typedef struct {
    GLuint program, vao;
    GLint input_size, texture_size, output_size, final_viewport_size, frame_count;
} gl_pass;

struct fd2_glsl {
    SDL_Window *window;
    SDL_GLContext context;
    gl_functions gl;
    int logical_height;
    SDL_RendererLogicalPresentation mode;
    gl_pass first, second;
    GLuint frame_textures[1 + HISTORY_FRAMES];
    int history_depth, history_available, frame_slot;
    GLuint framebuffer, intermediate;
    int intermediate_w, intermediate_h;
    bool second_upscales;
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

typedef struct {
    size_t offset, length;
    const char *text;
} glsl_edit;

/* cnc-ddraw v7.1.0.0 shader-package.zip 原始字节。只改编译副本，保留磁盘文件。 */
static const glsl_edit caligari_edits[] = {
    {4084, 5, " "}, {4106, 2, " "}, {4125, 2, " "},
};
static const glsl_edit glow_edits[] = {
    {818, 5, "PHASE"}, {3579, 34, ""},
};
static const glsl_edit sedi_edits[] = {
    {2899, 144, "#define Size SourceSize"}, {3241, 22, "-= c2;\n\tc1 *= c1"}, {3991, 47, ""},
};
static const glsl_edit powervr_edits[] = {
    {2038, 25, "const float dithertable[16] = float[16]("}, {2128, 4, "\n)"},
    {3397, 25, "float ohyes = (dithertable[ditdex] - 1.0) * 0.1"}, {3435, 93, ""},
    {3691, 150, "vec4(floor(color.rgb * reduct.rgb) / reduct.rgb, color.a"},
};
static const glsl_edit pal_edits[] = {
    {4782, 30, " "}, {4842, 30, " "}, {4955, 30, " "}, {5013, 30, " "},
    {5126, 30, " "}, {5186, 30, " "}, {5298, 30, " "}, {5357, 30, " "},
    {5558, 1, ""}, {8445, 10, " "},
};
static const glsl_edit anaglyph_edits[] = {
    {4032, 35, "vec3((v_mode != 4.0) ? frame2.b : frame2.g)"},
};
/* GLSL 1.50 用一维数组保存 Bayer 阈值，数值和排列顺序不变。 */
static const glsl_edit bayer_edits[] = {
    {9, 2, "15"}, {2478, 20, "const int dither[64] = int[64]("},
    {2499, 1, ""}, {2528, 1, ""}, {2565, 1, ""}, {2596, 1, ""},
    {2631, 1, ""}, {2660, 1, ""}, {2698, 1, ""}, {2729, 1, ""},
    {2767, 1, ""}, {2796, 1, ""}, {2830, 1, ""}, {2861, 1, ""},
    {2864, 1, ""}, {2893, 1, ""}, {2896, 1, ""}, {2927, 3, ")"},
    {2982, 2, " * 8 + "},
};

static char *apply_cnc_ddraw_fixes(char *source, size_t size, const char *path) {
    static const struct {
        size_t size;
        Uint32 crc;
        const glsl_edit *edits;
        size_t count;
    } known[] = {
        {5880, 0xb618862d, caligari_edits, SDL_arraysize(caligari_edits)},
        {7998, 0xc9e3cb4a, glow_edits, SDL_arraysize(glow_edits)},
        {5440, 0x88edb8ca, sedi_edits, SDL_arraysize(sedi_edits)},
        {4972, 0xdd5d38d0, powervr_edits, SDL_arraysize(powervr_edits)},
        {9345, 0xf6bd385d, pal_edits, SDL_arraysize(pal_edits)},
        {4240, 0x5d965362, anaglyph_edits, SDL_arraysize(anaglyph_edits)},
        {3610, 0xbf94b798, bayer_edits, SDL_arraysize(bayer_edits)},
    };
    for (size_t i = 0; i < SDL_arraysize(known); ++i) {
        if (size != known[i].size || SDL_crc32(0, source, size) != known[i].crc) continue;
        const glsl_edit *edits = known[i].edits;
        size_t count = known[i].count;
        size_t end = 0, bytes = size;
        for (size_t j = 0; j < count; ++j) {
            if (edits[j].offset < end || edits[j].offset > size ||
                edits[j].length > size - edits[j].offset) {
                SDL_free(source);
                SDL_SetError("Invalid cnc-ddraw compatibility edit");
                return NULL;
            }
            end = edits[j].offset + edits[j].length;
            bytes = bytes - edits[j].length + strlen(edits[j].text);
        }
        char *fixed = SDL_malloc(bytes + 1);
        if (fixed) {
            char *out = fixed;
            size_t start = 0;
            for (size_t j = 0; j < count; ++j) {
                size_t unchanged = edits[j].offset - start;
                memcpy(out, source + start, unchanged);
                out += unchanged;
                size_t added = strlen(edits[j].text);
                memcpy(out, edits[j].text, added);
                out += added;
                start = edits[j].offset + edits[j].length;
            }
            memcpy(out, source + start, size - start + 1);
            SDL_Log("GLSL cnc-ddraw 7.1 compatibility edits applied: %s", path);
        }
        SDL_free(source);
        return fixed;
    }
    return source;
}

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
        if (source) {
            source[size] = 0;
            source = apply_cnc_ddraw_fixes(source, size, path);
        }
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

static GLuint compile_stage(const gl_functions *gl, GLenum type, const char *source,
                            bool force_core, bool *retry_core) {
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
            bool valid = *digits >= '1' && *digits <= '9' && suffix <= end &&
                         (suffix == end || !strncmp(suffix, "//", 2));
            bool legacy = valid && (number == 110 || number == 120);
            bool promote = valid && (number == 130 || number == 140 || (legacy && force_core));
            if (retry_core) *retry_core = legacy;
            if (!promote) version = token;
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
        gl->DeleteShader(stage);
        SDL_SetError("%s shader: %s", vertex ? "vertex" : "fragment", log);
        return 0;
    }
    return stage;
}

static bool check_gl(const gl_functions *gl, const char *action) {
    GLenum error = gl->GetError();
    return error == GL_NO_ERROR || SDL_SetError("%s: OpenGL error 0x%x", action, (unsigned)error);
}

static void bind_attribute(const gl_functions *gl, GLint loc, size_t offset) {
    if (loc < 0) return;
    gl->EnableVertexAttribArray((GLuint)loc);
    gl->VertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                            (const void *)offset);
}

static GLuint link_program(const gl_functions *gl, const char *source, bool force_core, bool *retry_core) {
    GLuint vertex = compile_stage(gl, GL_VERTEX_SHADER, source, force_core, retry_core);
    if (!vertex) return 0;
    GLuint fragment = compile_stage(gl, GL_FRAGMENT_SHADER, source, force_core, NULL);
    if (!fragment) {
        gl->DeleteShader(vertex);
        return 0;
    }
    GLuint program = gl->CreateProgram();
    if (!program) {
        gl->DeleteShader(vertex);
        gl->DeleteShader(fragment);
        SDL_SetError("Cannot create GLSL program");
        return 0;
    }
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
        gl->DeleteProgram(program);
        SDL_SetError("GLSL link: %s", log);
        return 0;
    }
    return program;
}

static GLint uniform_alias(const gl_functions *gl, GLuint program, const char *name, const char *alias) {
    GLint loc = gl->GetUniformLocation(program, name);
    return loc >= 0 ? loc : gl->GetUniformLocation(program, alias);
}

static bool prepare_pass(fd2_glsl *shader, gl_pass *pass, const char *source, bool second) {
    const gl_functions *gl = &shader->gl;
    bool retry_core = false;
    GLuint program = link_program(gl, source, false, &retry_core);
    /* 保留 Staging 的 1.10/1.20 语法。编译失败时仍可让 libretro 用 __VERSION__ 切换。 */
    if (!program && retry_core) program = link_program(gl, source, true, NULL);
    if (!program) return false;
    static const GLfloat identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    pass->program = program;
    gl->GenVertexArrays(1, &pass->vao);
    gl->BindVertexArray(pass->vao);
    /* cnc-ddraw v7.1.0.0 render_ogl.c 的 DOSBox Staging 属性和 uniform 后备名。 */
    GLint position = gl->GetAttribLocation(program, "VertexCoord");
    if (position < 0) position = gl->GetAttribLocation(program, "a_position");
    bind_attribute(gl, position, 0);
    bind_attribute(gl, gl->GetAttribLocation(program, "TexCoord"), 2 * sizeof(GLfloat));
    const char *const colors[] = {"Color", "COLOR"};
    for (size_t i = 0; i < SDL_arraysize(colors); ++i) {
        GLint loc = gl->GetAttribLocation(program, colors[i]);
        if (loc >= 0) gl->VertexAttrib4f((GLuint)loc, 1, 1, 1, 1);
    }

    gl->UseProgram(program);
    gl->UniformMatrix4fv(gl->GetUniformLocation(program, "MVPMatrix"), 1, GL_FALSE, identity);
    gl->Uniform1i(uniform_alias(gl, program, "Texture", "rubyTexture"), 0);
    gl->Uniform1i(gl->GetUniformLocation(program, "FrameDirection"), 1);
    pass->input_size = uniform_alias(gl, program, "InputSize", "rubyInputSize");
    pass->texture_size = uniform_alias(gl, program, "TextureSize", "rubyTextureSize");
    pass->output_size = uniform_alias(gl, program, "OutputSize", "rubyOutputSize");
    pass->final_viewport_size = gl->GetUniformLocation(program, "FinalViewportSize");
    pass->frame_count = uniform_alias(gl, program, "FrameCount", "rubyFrameCount");
    gl->Uniform2f(pass->input_size, VGA_W, VGA_H);
    gl->Uniform2f(pass->texture_size, VGA_W, VGA_H);
    gl->Uniform2f(pass->output_size, 1, 1);
    gl->Uniform2f(pass->final_viewport_size, 1, 1);
    gl->Uniform1i(pass->frame_count, 0);

    for (int i = 0; i < HISTORY_FRAMES; ++i) {
        char name[24];
        SDL_snprintf(name, sizeof(name), "Prev%dTexture", i);
        GLint sampler = gl->GetUniformLocation(program, i ? name : "PrevTexture");
        if (sampler < 0) continue;
        gl->Uniform1i(sampler, HISTORY_UNIT + i);
        SDL_snprintf(name, sizeof(name), "Prev%dTexCoord", i);
        bind_attribute(gl, gl->GetAttribLocation(program, i ? name : "PrevTexCoord"), 2 * sizeof(GLfloat));
        shader->history_depth = SDL_max(shader->history_depth, i + 1);
    }
    if (second) {
        /* cnc-ddraw v7.1.0.0 的 .pass1 可同时读取未经滤镜的原始帧。 */
        gl->Uniform1i(gl->GetUniformLocation(program, "PassPrev2Texture"), 1);
        gl->Uniform2f(gl->GetUniformLocation(program, "PassPrev2TextureSize"), VGA_W, VGA_H);
    }
    return check_gl(gl, "GLSL program setup");
}

static void bind_filtered_texture(const gl_functions *gl, GLuint texture, GLint filter) {
    gl->BindTexture(GL_TEXTURE_2D, texture);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static bool prepare_gl(fd2_glsl *shader, const char *source, const char *companion, bool linear) {
    const gl_functions *gl = &shader->gl;
    /* 屏幕和中间纹理都按从顶边开始采样。离屏时把顶行画到纹理第 0 行。 */
    static const GLfloat quads[][4] = {
        {-1, -1, 0, 1}, {1, -1, 1, 1}, {-1, 1, 0, 0}, {1, 1, 1, 0},
        {-1, -1, 0, 0}, {1, -1, 1, 0}, {-1, 1, 0, 1}, {1, 1, 1, 1}
    };
    GLuint buffer = 0;
    gl->GenBuffers(1, &buffer);
    gl->BindBuffer(GL_ARRAY_BUFFER, buffer);
    gl->BufferData(GL_ARRAY_BUFFER, sizeof(quads), quads, GL_STATIC_DRAW);
    if (!prepare_pass(shader, &shader->first, source, false)) return false;
    if (companion && !prepare_pass(shader, &shader->second, companion, true)) {
        char error[1024];
        SDL_strlcpy(error, SDL_GetError(), sizeof(error));
        return SDL_SetError(".pass1: %s", error);
    }
    GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    gl->GenTextures(shader->history_depth + 1, shader->frame_textures);
    for (int i = 0; i <= shader->history_depth; ++i) {
        bind_filtered_texture(gl, shader->frame_textures[i], filter);
        gl->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VGA_W, VGA_H, 0, GL_BGRA,
                       GL_UNSIGNED_INT_8_8_8_8_REV, NULL);
    }
    if (companion) {
        gl->GenFramebuffers(1, &shader->framebuffer);
        gl->GenTextures(1, &shader->intermediate);
        bind_filtered_texture(gl, shader->intermediate, filter);
    }
    gl->ClearColor(0, 0, 0, 1);
    return check_gl(gl, "GLSL setup");
}

fd2_glsl *fd2_glsl_open(SDL_Window **window, const char *title, const char *path,
                       int scale, int logical_height, bool linear,
                       SDL_WindowFlags flags, SDL_RendererLogicalPresentation mode) {
    char *source = load_source(path);
    if (!source) return NULL;
    char *pass_path = NULL, *companion = NULL;
    if (SDL_asprintf(&pass_path, "%s.pass1", path) < 0) {
        SDL_free(source);
        return NULL;
    }
    if (SDL_GetPathInfo(pass_path, NULL)) {
        companion = load_source(pass_path);
        if (!companion) {
            SDL_free(pass_path);
            SDL_free(source);
            return NULL;
        }
    } else SDL_ClearError();
    SDL_free(pass_path);
    fd2_glsl *shader = SDL_calloc(1, sizeof(*shader));
    if (!shader) {
        SDL_free(companion);
        SDL_free(source);
        return NULL;
    }
    shader->logical_height = logical_height;
    shader->mode = mode;
    /* 与 cnc-ddraw v7.1.0.0 一致，xBRZ 双遍及 -pass1scale 由末遍放大。 */
    const char *name = path + SDL_strlen(path);
    while (name > path && name[-1] != '/' && name[-1] != '\\') --name;
    shader->second_upscales = companion &&
        (SDL_strcmp(name, "xbrz-freescale-multipass.glsl") == 0 || SDL_strstr(name, "-pass1scale"));

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    shader->window = SDL_CreateWindow(title, VGA_W * scale, logical_height * scale,
                                      flags | SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (shader->window) shader->context = SDL_GL_CreateContext(shader->window);
    bool ready = shader->context && load_gl(&shader->gl) && prepare_gl(shader, source, companion, linear);
    SDL_free(companion);
    SDL_free(source);
    if (ready) {
        SDL_GL_SetSwapInterval(0);
        if ((flags & SDL_WINDOW_HIDDEN) || SDL_ShowWindow(shader->window)) {
            SDL_GL_ResetAttributes();
            *window = shader->window;
            SDL_Log("GLSL shader loaded: %s%s", path, shader->second.program ? " (+ .pass1)" : "");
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

static bool size_intermediate(fd2_glsl *shader, int w, int h) {
    if (shader->intermediate_w == w && shader->intermediate_h == h) return true;
    const gl_functions *gl = &shader->gl;
    gl->BindTexture(GL_TEXTURE_2D, shader->intermediate);
    gl->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    if (!check_gl(gl, "GLSL intermediate texture")) return false;
    gl->BindFramebuffer(GL_FRAMEBUFFER, shader->framebuffer);
    gl->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shader->intermediate, 0);
    GLenum status = gl->CheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        return SDL_SetError("GLSL framebuffer incomplete: 0x%x", (unsigned)status);
    shader->intermediate_w = w;
    shader->intermediate_h = h;
    return true;
}

static void draw_pass(const gl_functions *gl, const gl_pass *pass, int src_w, int src_h,
                      int x, int y, int w, int h, int final_w, int final_h,
                      GLint frame, bool offscreen) {
    gl->UseProgram(pass->program);
    gl->BindVertexArray(pass->vao);
    gl->Viewport(x, y, w, h);
    gl->Uniform2f(pass->input_size, (GLfloat)src_w, (GLfloat)src_h);
    gl->Uniform2f(pass->texture_size, (GLfloat)src_w, (GLfloat)src_h);
    /* -pass1scale 的首遍也读取最终视口尺寸。 */
    gl->Uniform2f(pass->output_size, (GLfloat)final_w, (GLfloat)final_h);
    gl->Uniform2f(pass->final_viewport_size, (GLfloat)final_w, (GLfloat)final_h);
    gl->Uniform1i(pass->frame_count, frame);
    gl->DrawArrays(GL_TRIANGLE_STRIP, offscreen ? 4 : 0, 4);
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
    bool two_passes = shader->second.program != 0;
    int intermediate_w = shader->second_upscales ? VGA_W : dst_w;
    int intermediate_h = shader->second_upscales ? VGA_H : dst_h;
    if (two_passes && !size_intermediate(shader, intermediate_w, intermediate_h)) return false;

    GLuint input = shader->frame_textures[shader->frame_slot];
    int slots = shader->history_depth + 1;
    gl->BindTexture(GL_TEXTURE_2D, input);
    gl->TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VGA_W, VGA_H, GL_BGRA,
                      GL_UNSIGNED_INT_8_8_8_8_REV, shader->pixels);
    /* 历史尚未填满时，用最早一帧填补缺少的采样。 */
    for (int i = 0; i < shader->history_depth; ++i) {
        int age = SDL_min(i + 1, shader->history_available);
        int slot = (shader->frame_slot + slots - age) % slots;
        gl->ActiveTexture(GL_TEXTURE0 + HISTORY_UNIT + (GLenum)i);
        gl->BindTexture(GL_TEXTURE_2D, shader->frame_textures[slot]);
    }
    gl->ActiveTexture(GL_TEXTURE0);
    const gl_pass *final = &shader->first;
    int src_w = VGA_W, src_h = VGA_H;
    GLint frame = (GLint)((shader->frames + 1u) & SDL_MAX_SINT32);
    if (two_passes) {
        gl->BindFramebuffer(GL_FRAMEBUFFER, shader->framebuffer);
        gl->Clear(GL_COLOR_BUFFER_BIT);
        draw_pass(gl, &shader->first, VGA_W, VGA_H, 0, 0, intermediate_w, intermediate_h,
                  dst_w, dst_h, frame, true);
        gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl->ActiveTexture(GL_TEXTURE1);
        gl->BindTexture(GL_TEXTURE_2D, input);
        gl->ActiveTexture(GL_TEXTURE0);
        gl->BindTexture(GL_TEXTURE_2D, shader->intermediate);
        final = &shader->second;
        src_w = intermediate_w;
        src_h = intermediate_h;
    }
    int top = (height - dst_h) / 2;
    gl->Clear(GL_COLOR_BUFFER_BIT);
    draw_pass(gl, final, src_w, src_h, (width - dst_w) / 2, height - top - dst_h,
              dst_w, dst_h, dst_w, dst_h, frame, false);
    if (!check_gl(gl, "GLSL draw") || !SDL_GL_SwapWindow(shader->window)) return false;
    ++shader->frames;
    shader->frame_slot = (shader->frame_slot + 1) % slots;
    shader->history_available = SDL_min(shader->history_available + 1, shader->history_depth);
    return true;
}

void fd2_glsl_close(fd2_glsl *shader) {
    if (!shader) return;
    /* 此上下文独占程序、VAO、缓冲和纹理，销毁上下文时一起释放。 */
    if (shader->context) SDL_GL_DestroyContext(shader->context);
    SDL_free(shader);
}
#endif
