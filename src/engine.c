#include "engine.h"

#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <spng.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <khash.h>

#define WIDTH 640
#define HEIGHT 480
#define DT (1.0 / 60.0)
#define MAX_QUADS 4096
#define MAX_TEXTURES 128

typedef struct {
    float x;
    float y;
    float u;
    float v;
} Vertex;

typedef struct {
    int first;
    int count;
    GLuint tex;
} Cmd;

typedef struct {
    char *path;
    GLuint id;
    int w;
    int h;
} Texture;

KHASH_MAP_INIT_STR(texture_cache, int)

typedef struct {
    GLFWwindow *win;
    lua_State *L;
    GLuint prog;
    GLuint vbo;
    GLuint white;
    int scale;
    int show_fps;
    int vsync;
    Vertex verts[MAX_QUADS * 6];
    Cmd cmds[MAX_QUADS];
    Texture tex[MAX_TEXTURES];
    int nverts;
    int ncmds;
    int ntex;
    int fps_frames;
    double fps_time;
    char script[512];
    char dir[512];
    unsigned char gp[6];
    khash_t(texture_cache) *texture_cache;
} Engine;

static Engine E;

// aqui embaixo tem os shaders de renderização do projeto. são ridiculamente simples, então esses shaders
// pequenos e estaveis ficam embedados pra reduzir arquivos soltos, evitar dor de cabeça com caminho e cópia no build
// e deixar a engine autocontida e beeeem mais previsivel pro desafio

// esse shader só converte os vértices de pixels de tela pra clip space do opengl
// e repassa a uv pra próxima etapa
static const char *VS =
    "#version 120\n"
    "\n"
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "\n"
    "uniform vec2 u_res;\n"
    "\n"
    "varying vec2 v_uv;\n"
    "\n"
    "void main() {\n"
    "    vec2 p = vec2(\n"
    "        a_pos.x / (u_res.x * 0.5) - 1.0,\n"
    "        1.0 - a_pos.y / (u_res.y * 0.5)\n"
    "    );\n"
    "\n"
    "    gl_Position = vec4(p, 0.0, 1.0);\n"
    "\n"
    "    v_uv = a_uv;\n"
    "}\n";

// aqui a gpu lê a textura usando a uv interpolada e devolve a cor final do pixel
static const char *FS =
    "#version 120\n"
    "\n"
    "uniform sampler2D u_tex;\n"
    "\n"
    "varying vec2 v_uv;\n"
    "\n"
    "void main() {\n"
    "    gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

static char *dupstr(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);

    if (p != NULL) {
        memcpy(p, s, n);
    }

    return p;
}

static int exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static void usage(const char *a0) {
    fprintf(stderr, "usage: %s <script.lua> [--fps] [--scale=n] [--vsync]\n", a0);
}

static void split_dir(const char *path, char out[512]) {
    const char *slash = strrchr(path, '/');
    size_t len;

    if (slash == NULL) {
        memcpy(out, ".", 2);
        return;
    }

    len = (size_t)(slash - path);
    if (len > 511) {
        len = 511;
    }

    memcpy(out, path, len);
    out[len] = 0;
}

static void resolve_script(const char *in, char out[512]) {
    char alt[512];

    if (exists(in)) {
        snprintf(out, sizeof(E.script), "%s", in);
        return;
    }

    // se o nome veio pelado, tenta no diretório de jogos antes de desistir
    if (strchr(in, '/') == NULL) {
        snprintf(alt, sizeof(alt), "games/%s", in);
        if (exists(alt)) {
            snprintf(out, sizeof(E.script), "%s", alt);
            return;
        }
    }

    snprintf(out, sizeof(E.script), "%s", in);
}

static void asset_path(const char *raw, char out[512]) {
    size_t dir_len;
    size_t raw_len;

    if (raw[0] == '/' || E.dir[0] == 0) {
        snprintf(out, 512, "%s", raw);
        return;
    }

    dir_len = strlen(E.dir);
    raw_len = strlen(raw);
    if (dir_len + 1 + raw_len >= 512) {
        out[0] = 0;
        return;
    }

    // os assets andam junto com o script. dai isso evita cwd estranho quebrando png do nada
    memcpy(out, E.dir, dir_len);
    out[dir_len] = '/';
    memcpy(out + dir_len + 1, raw, raw_len + 1);
}

static GLuint shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    char log[1024];

    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);

    if (ok) {
        return s;
    }

    glGetShaderInfoLog(s, sizeof(log), NULL, log);
    fprintf(stderr, "shader: %s\n", log);
    glDeleteShader(s);
    return 0;
}

static int init_gl(void) {
    GLuint vs;
    GLuint fs;
    GLint ok = 0;
    unsigned char px[4] = {255, 255, 255, 255};

    vs = shader(GL_VERTEX_SHADER, VS);
    fs = shader(GL_FRAGMENT_SHADER, FS);
    if (!vs || !fs) {
        return 0;
    }

    E.prog = glCreateProgram();
    glAttachShader(E.prog, vs);
    glAttachShader(E.prog, fs);
    glBindAttribLocation(E.prog, 0, "a_pos");
    glBindAttribLocation(E.prog, 1, "a_uv");
    glLinkProgram(E.prog);
    glGetProgramiv(E.prog, GL_LINK_STATUS, &ok);

    glDeleteShader(vs);
    glDeleteShader(fs);

    if (!ok) {
        return 0;
    }

    // esse vbo é um staging grandão pros quads do frame inteiro
    glGenBuffers(1, &E.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, E.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(E.verts), NULL, GL_DYNAMIC_DRAW);

    // rect usa essa textura branca 1x1 e cai no mesmo pipeline do png
    glGenTextures(1, &E.white);
    glBindTexture(GL_TEXTURE_2D, E.white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    return 1;
}

static int texture_cache_get(const char *path) {
    khiter_t it;

    if (E.texture_cache == NULL) {
        return -1;
    }

    it = kh_get(texture_cache, E.texture_cache, path);
    if (it == kh_end(E.texture_cache)) {
        return -1;
    }

    return kh_value(E.texture_cache, it);
}

static int texture_cache_put(char *path, int index) {
    int ret;
    khiter_t it;

    if (E.texture_cache == NULL) {
        return 0;
    }

    it = kh_put(texture_cache, E.texture_cache, path, &ret);
    if (ret < 0) {
        return 0;
    }

    kh_value(E.texture_cache, it) = index;
    return 1;
}

static Texture *load_texture(const char *raw) {
    char path[512];
    FILE *fp;
    spng_ctx *ctx;
    struct spng_ihdr ihdr;
    size_t size;
    unsigned char *pixels;
    GLuint id;
    int index;

    asset_path(raw, path);
    if (path[0] == 0) {
        return NULL;
    }

    // khashzinho pra evitar busca linear
    index = texture_cache_get(path);
    if (index >= 0) {
        return &E.tex[index];
    }

    if (E.ntex >= MAX_TEXTURES) {
        return NULL;
    }

    fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }

    ctx = spng_ctx_new(0);
    pixels = NULL;
    id = 0;

    if (!ctx ||
        spng_set_png_file(ctx, fp) ||
        spng_get_ihdr(ctx, &ihdr) ||
        spng_decoded_image_size(ctx, SPNG_FMT_RGBA8, &size)) {
        goto fail;
    }

    pixels = malloc(size);
    if (!pixels || spng_decode_image(ctx, pixels, size, SPNG_FMT_RGBA8, 0)) {
        goto fail;
    }

    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        (GLsizei)ihdr.width,
        (GLsizei)ihdr.height,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        pixels
    );
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    E.tex[E.ntex] = (Texture){
        .path = dupstr(path),
        .id = id,
        .w = (int)ihdr.width,
        .h = (int)ihdr.height,
    };
    if (E.tex[E.ntex].path == NULL) {
        goto fail;
    }

    if (!texture_cache_put(E.tex[E.ntex].path, E.ntex)) {
        free(E.tex[E.ntex].path);
        E.tex[E.ntex].path = NULL;
        goto fail;
    }

    free(pixels);
    spng_ctx_free(ctx);
    fclose(fp);
    return &E.tex[E.ntex++];

fail:
    if (id) {
        glDeleteTextures(1, &id);
    }
    free(pixels);
    if (ctx) {
        spng_ctx_free(ctx);
    }
    fclose(fp);
    return NULL;
}

static void quad(float x, float y, float w, float h, GLuint tex) {
    Vertex *v;

    if (E.ncmds >= MAX_QUADS || E.nverts + 6 > MAX_QUADS * 6) {
        return;
    }

    v = &E.verts[E.nverts];
    v[0] = (Vertex){x, y, 0, 0};
    v[1] = (Vertex){x + w, y, 1, 0};
    v[2] = (Vertex){x, y + h, 0, 1};
    v[3] = (Vertex){x + w, y, 1, 0};
    v[4] = (Vertex){x + w, y + h, 1, 1};
    v[5] = (Vertex){x, y + h, 0, 1};

    // se a textura bate com a anterior, só estica o drawcall. baratinho e suficiente pro desafio (eu espero))
    if (E.ncmds && E.cmds[E.ncmds - 1].tex == tex) {
        E.cmds[E.ncmds - 1].count += 6;
    } else {
        E.cmds[E.ncmds++] = (Cmd){E.nverts, 6, tex};
    }

    E.nverts += 6;
}

static int l_rect(lua_State *L) {
    quad(
        (float)luaL_checknumber(L, 1),
        (float)luaL_checknumber(L, 2),
        (float)luaL_checknumber(L, 3),
        (float)luaL_checknumber(L, 4),
        E.white
    );
    return 0;
}

static int l_png(lua_State *L) {
    float x = (float)luaL_checknumber(L, 1);
    float y = (float)luaL_checknumber(L, 2);
    const char *path = luaL_checkstring(L, 3);
    Texture *t = load_texture(path);

    if (!t) {
        return luaL_error(L, "png: %s", path);
    }

    quad(x, y, (float)t->w, (float)t->h, t->id);
    return 0;
}

static int load_script_state(void) {
    lua_State *L = luaL_newstate();

    if (!L) {
        return 0;
    }

    luaL_openlibs(L);

    lua_pushcfunction(L, l_rect);
    lua_setglobal(L, "rect");

    lua_pushcfunction(L, l_png);
    lua_setglobal(L, "png");

    lua_pushinteger(L, WIDTH);
    lua_setglobal(L, "WIDTH");

    lua_pushinteger(L, HEIGHT);
    lua_setglobal(L, "HEIGHT");

    if (luaL_loadfile(L, E.script) || lua_pcall(L, 0, 0, 0)) {
        fprintf(stderr, "lua: %s\n", lua_tostring(L, -1));
        lua_close(L);
        return 0;
    }

    E.L = L;
    return 1;
}

static void call_key(const char *name, int pressed) {
    if (!E.L) {
        return;
    }

    lua_getglobal(E.L, "key");
    if (!lua_isfunction(E.L, -1)) {
        lua_pop(E.L, 1);
        return;
    }

    lua_pushstring(E.L, name);
    lua_pushboolean(E.L, pressed);

    if (lua_pcall(E.L, 2, 0, 0)) {
        fprintf(stderr, "key: %s\n", lua_tostring(E.L, -1));
        lua_pop(E.L, 1);
    }
}

static const char *key_name(int key, char buf[2]) {
    static const struct {
        int key;
        const char *name;
    } map[] = {
        {GLFW_KEY_UP, "up"},
        {GLFW_KEY_DOWN, "down"},
        {GLFW_KEY_LEFT, "left"},
        {GLFW_KEY_RIGHT, "right"},
        {GLFW_KEY_SPACE, "space"},
        {GLFW_KEY_ENTER, "enter"},
        {GLFW_KEY_ESCAPE, "escape"},
        {GLFW_KEY_TAB, "tab"},
    };
    size_t i;

    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
        buf[0] = (char)('a' + key - GLFW_KEY_A);
        buf[1] = 0;
        return buf;
    }

    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
        buf[0] = (char)('0' + key - GLFW_KEY_0);
        buf[1] = 0;
        return buf;
    }

    for (i = 0; i < sizeof(map) / sizeof(*map); ++i) {
        if (map[i].key == key) {
            return map[i].name;
        }
    }

    return NULL;
}

static void on_key(GLFWwindow *win, int key, int scancode, int action, int mods) {
    char buf[2];
    const char *name;

    (void)win;
    (void)scancode;
    (void)mods;

    if (action == GLFW_REPEAT) {
        return;
    }

    name = key_name(key, buf);
    if (name) {
        call_key(name, action == GLFW_PRESS);
    }
}

static void poll_gamepad(void) {
    static const struct {
        int btn;
        const char *name;
        int axis;
        float sign;
    } map[] = {
        {GLFW_GAMEPAD_BUTTON_DPAD_UP, "up", GLFW_GAMEPAD_AXIS_LEFT_Y, -1.0f},
        {GLFW_GAMEPAD_BUTTON_DPAD_DOWN, "down", GLFW_GAMEPAD_AXIS_LEFT_Y, 1.0f},
        {GLFW_GAMEPAD_BUTTON_DPAD_LEFT, "left", GLFW_GAMEPAD_AXIS_LEFT_X, -1.0f},
        {GLFW_GAMEPAD_BUTTON_DPAD_RIGHT, "right", GLFW_GAMEPAD_AXIS_LEFT_X, 1.0f},
        {GLFW_GAMEPAD_BUTTON_A, "space", -1, 0.0f},
        {GLFW_GAMEPAD_BUTTON_START, "enter", -1, 0.0f},
    };
    GLFWgamepadstate s;
    int i;

    // gamepad entra no mesmo callback do teclado. o jogo nem precisa saber quem gerou o evento
    if (!glfwJoystickIsGamepad(GLFW_JOYSTICK_1) || !glfwGetGamepadState(GLFW_JOYSTICK_1, &s)) {
        for (i = 0; i < 6; ++i) {
            if (E.gp[i]) {
                E.gp[i] = 0;
                call_key(map[i].name, 0);
            }
        }
        return;
    }

    for (i = 0; i < 6; ++i) {
        int cur = s.buttons[map[i].btn] == GLFW_PRESS ||
                  (map[i].axis >= 0 && s.axes[map[i].axis] * map[i].sign > 0.5f);

        if (cur != E.gp[i]) {
            E.gp[i] = (unsigned char)cur;
            call_key(map[i].name, cur);
        }
    }
}

static void tick(void) {
    if (!E.L) {
        return;
    }

    lua_getglobal(E.L, "tick");
    if (!lua_isfunction(E.L, -1)) {
        lua_pop(E.L, 1);
        return;
    }

    if (lua_pcall(E.L, 0, 0, 0)) {
        fprintf(stderr, "tick: %s\n", lua_tostring(E.L, -1));
        lua_pop(E.L, 1);
    }
}

static void present(void) {
    int w;
    int h;
    int i;

    glfwGetFramebufferSize(E.win, &w, &h);
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    if (!E.nverts) {
        return;
    }

    glUseProgram(E.prog);
    glUniform2f(glGetUniformLocation(E.prog, "u_res"), WIDTH, HEIGHT);
    glUniform1i(glGetUniformLocation(E.prog, "u_tex"), 0);

    glBindBuffer(GL_ARRAY_BUFFER, E.vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(Vertex) * E.nverts, E.verts);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)(2 * sizeof(float)));

    for (i = 0; i < E.ncmds; ++i) {
        glBindTexture(GL_TEXTURE_2D, E.cmds[i].tex);
        glDrawArrays(GL_TRIANGLES, E.cmds[i].first, E.cmds[i].count);
    }

    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisable(GL_BLEND);
}

static void cleanup(void) {
    int i;
    khiter_t it;

    if (E.L) {
        lua_close(E.L);
    }

    if (E.texture_cache) {
        for (it = kh_begin(E.texture_cache); it != kh_end(E.texture_cache); ++it) {
            if (kh_exist(E.texture_cache, it)) {
                kh_key(E.texture_cache, it) = NULL;
            }
        }
        kh_destroy(texture_cache, E.texture_cache);
    }

    for (i = 0; i < E.ntex; ++i) {
        free(E.tex[i].path);
        glDeleteTextures(1, &E.tex[i].id);
    }

    if (E.white) {
        glDeleteTextures(1, &E.white);
    }
    if (E.vbo) {
        glDeleteBuffers(1, &E.vbo);
    }
    if (E.prog) {
        glDeleteProgram(E.prog);
    }
    if (E.win) {
        glfwDestroyWindow(E.win);
    }

    glfwTerminate();
}

int engine_run(int argc, char **argv) {
    double prev;
    double acc = DT;
    int i;

    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    memset(&E, 0, sizeof(E));
    E.scale = 1;
    E.texture_cache = kh_init(texture_cache);

    if (E.texture_cache == NULL) {
        fprintf(stderr, "texture cache init failed\n");
        return 1;
    }

    resolve_script(argv[1], E.script);
    split_dir(E.script, E.dir);

    for (i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--fps")) {
            E.show_fps = 1;
        } else if (!strcmp(argv[i], "--vsync")) {
            E.vsync = 1;
        } else if (!strncmp(argv[i], "--scale=", 8)) {
            E.scale = atoi(argv[i] + 8);
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    if (E.scale < 1) {
        E.scale = 1;
    }

    if (!exists(E.script)) {
        fprintf(stderr, "script not found: %s\n", argv[1]);
        return 1;
    }

    if (!glfwInit()) {
        fprintf(stderr, "glfw init failed\n");
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);

    E.win = glfwCreateWindow(WIDTH * E.scale, HEIGHT * E.scale, "gamba", NULL, NULL);
    if (!E.win) {
        fprintf(stderr, "window create failed\n");
        cleanup();
        return 1;
    }

    glfwMakeContextCurrent(E.win);
    glfwSwapInterval(E.vsync ? 1 : 0);
    glfwSetKeyCallback(E.win, on_key);

    if (!gladLoadGL((GLADloadfunc)glfwGetProcAddress) || !init_gl() || !load_script_state()) {
        cleanup();
        return 1;
    }

    prev = glfwGetTime();
    while (!glfwWindowShouldClose(E.win)) {
        double now;
        double dt;
        int ran = 0;

        glfwPollEvents();
        poll_gamepad();

        now = glfwGetTime();
        dt = now - prev;
        if (dt > 0.25) {
            dt = 0.25;
        }
        prev = now;
        acc += dt;

        while (acc >= DT && !glfwWindowShouldClose(E.win)) {
            // limpar os contadores aqui faz cada frame nascer do zero sem lixo do anterior
            E.nverts = 0;
            E.ncmds = 0;
            tick();
            acc -= DT;
            ran = 1;
        }

        if (ran) {
            present();
            glfwSwapBuffers(E.win);

            if (E.show_fps) {
                ++E.fps_frames;
                if (!E.fps_time) {
                    E.fps_time = now;
                }
                if (now - E.fps_time >= 1.0) {
                    char title[64];

                    snprintf(title, sizeof(title), "gamba - %d fps", E.fps_frames);
                    glfwSetWindowTitle(E.win, title);
                    E.fps_frames = 0;
                    E.fps_time = now;
                }
            }
        }
    }

    cleanup();
    return 0;
}
