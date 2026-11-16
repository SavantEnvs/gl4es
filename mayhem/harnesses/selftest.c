/* gl4es known-answer self-test (run by mayhem/test.sh).
 *
 * Upstream's own tests replay apitrace captures against a real GLES display, which a
 * container does not have.  This drives the same public GL entry points the fuzz targets
 * use, on top of the fake GLES driver, and checks what gl4es hands the driver: the GLSL ES
 * produced from desktop GLSL and from ARB programs, the pixels produced by the software
 * DXT decoder, the pixel converters and glDrawPixels, and the draw calls, matrices, light and
 * raster state that immediate mode, display lists and client arrays produce.  Prints "ok <n> <name>" / "not ok <n> <name>" lines
 * and a final "summary passed=<p> failed=<f>". */
#include <stdio.h>
#include <string.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include "fake_gles.h"

static int passed, failed, num;

static void check(const char *name, int cond, const char *detail) {
    num++;
    if (cond) {
        passed++;
        printf("ok %d %s\n", num, name);
    } else {
        failed++;
        printf("not ok %d %s\n", num, name);
        if (detail) printf("# got:\n%s\n", detail);
    }
}

static const char *compile(GLenum type, const char *src) {
    fake_reset_shader_source();
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    glDeleteShader(sh);
    return fake_last_shader_source();
}

static const char *arb(GLenum target, const char *src) {
    fake_reset_shader_source();
    GLuint p = 0;
    glGenProgramsARB(1, &p);
    glBindProgramARB(target, p);
    glProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(src), src);
    return fake_last_shader_source();
}

static int pixels_are(const fake_tex_upload_t *u, int first, int count, const unsigned char rgba[4]) {
    for (int i = first; i < first + count; i++)
        if ((size_t)(i * 4 + 4) > u->size || memcmp(u->data + i * 4, rgba, 4)) return 0;
    return 1;
}

int main(void) {
    fake_gles_init();
    const char *out;

    out = compile(GL_VERTEX_SHADER,
                  "#version 120\nvoid main(){ gl_Position = ftransform(); gl_FrontColor = gl_Color; }\n");
    check("glsl_vertex_version", !strncmp(out, "#version 100\n", 13), out);
    check("glsl_vertex_ftransform",
          strstr(out, "return _gl4es_ModelViewProjectionMatrix * _gl4es_Vertex;") != NULL &&
              strstr(out, "attribute highp vec4 _gl4es_Vertex;") != NULL, out);
    check("glsl_vertex_builtins",
          strstr(out, "_gl4es_FrontColor = _gl4es_Color;") != NULL && !strstr(out, "gl_FrontColor"), out);

    out = compile(GL_FRAGMENT_SHADER,
                  "#version 120\nuniform sampler2D tex;\n"
                  "void main(){ gl_FragColor = texture2D(tex, gl_TexCoord[0].xy) * gl_Color; }\n");
    check("glsl_fragment_builtins",
          !strncmp(out, "#version 100\n", 13) && !strstr(out, "gl_TexCoord[") && !strstr(out, " gl_Color") &&
              strstr(out, "uniform sampler2D tex;") != NULL, out);

    out = arb(GL_VERTEX_PROGRAM_ARB,
              "!!ARBvp1.0\nMOV result.position, vertex.position;\nMOV result.color, vertex.color;\nEND\n");
    check("arb_vertex_mov",
          strstr(out, "gl_Position = _gl4es_Vertex;") != NULL &&
              strstr(out, "_gl4es_FrontColor = _gl4es_Color;") != NULL, out);

    out = arb(GL_FRAGMENT_PROGRAM_ARB, "!!ARBfp1.0\nMOV result.color, fragment.color;\nEND\n");
    check("arb_fragment_mov", strstr(out, "gl_FragColor") != NULL && strstr(out, "void main()") != NULL, out);

    out = arb(GL_VERTEX_PROGRAM_ARB, "!!ARBvp1.0\nFOO result.position;\nEND\n");
    GLint pos = -5;
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
    const char *err = (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB);
    check("arb_error_report", err && !strcmp(err, "Unknown operand") && pos == 14, err ? err : "(null)");

    /* DXT1 block: color0 = 0xF800 (red), color1 = 0x001F (blue); row 0 uses index 1. */
    static const unsigned char red[4] = {0xff, 0, 0, 0xff}, blue[4] = {0, 0, 0xff, 0xff};
    unsigned char blk[8] = {0x00, 0xF8, 0x1F, 0x00, 0x55, 0x00, 0x00, 0x00};
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    fake_reset_tex_upload();
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, 4, 4, 0, 8, blk);
    const fake_tex_upload_t *u = fake_last_tex_upload();
    check("dxt1_decode_format", u->calls == 1 && u->format == GL_RGBA && u->type == GL_UNSIGNED_BYTE &&
                                    u->width == 4 && u->height == 4, NULL);
    check("dxt1_decode_pixels", pixels_are(u, 0, 4, blue) && pixels_are(u, 4, 12, red), NULL);

    float fpx[3] = {1.0f, 0.5f, 0.0f};
    fake_reset_tex_upload();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGB, GL_FLOAT, fpx);
    check("float_rgb_to_ubyte", u->format == GL_RGB && u->type == GL_UNSIGNED_BYTE && u->size == 3 &&
                                    u->data[0] == 0xff && u->data[1] == 0x7f && u->data[2] == 0, NULL);

    unsigned char bgra[4] = {10, 20, 30, 40};
    fake_reset_tex_upload();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_BGRA, GL_UNSIGNED_BYTE, bgra);
    check("bgra_upload", u->format == GL_BGRA && u->size == 4 && !memcmp(u->data, bgra, 4), NULL);

    unsigned char lum[2] = {7, 9};
    fake_reset_tex_upload();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 2, 1, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, lum);
    check("luminance_upload", u->format == GL_LUMINANCE && u->size == 2 && u->data[0] == 7 && u->data[1] == 9,
          NULL);

    /* matrices (matrix.c) */
    char d[256];
    GLfloat m[16];
    GLint depth = 0;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(1, 2, 3);
    glPushMatrix();
    glRotatef(90, 0, 0, 1);
    glGetIntegerv(GL_MODELVIEW_STACK_DEPTH, &depth);
    int pushed = depth == 2;
    glPopMatrix();
    glGetIntegerv(GL_MODELVIEW_STACK_DEPTH, &depth);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    snprintf(d, sizeof d, "depth=%d m0=%g m12..14=%g,%g,%g", depth, m[0], m[12], m[13], m[14]);
    check("matrix_push_pop", pushed && depth == 1 && m[0] == 1 && m[12] == 1 && m[13] == 2 && m[14] == 3, d);
    glLoadIdentity();

    /* display lists (list.c): GL_COMPILE records without executing, glCallList replays */
    glNewList(1, GL_COMPILE);
    glTranslatef(4, 5, 6);
    glColor4f(0.25f, 0.5f, 0.75f, 1.0f);
    glEndList();
    GLfloat col[4] = {0};
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    int not_run = m[12] == 0;
    glColor4f(1, 1, 1, 1);
    glCallList(1);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    glGetFloatv(GL_CURRENT_COLOR, col);
    snprintf(d, sizeof d, "before=%d m12..14=%g,%g,%g color=%g,%g,%g,%g", not_run, m[12], m[13], m[14], col[0],
             col[1], col[2], col[3]);
    check("list_compile_then_call", not_run && m[12] == 4 && m[13] == 5 && m[14] == 6 && col[0] == 0.25f &&
                                        col[1] == 0.5f && col[2] == 0.75f, d);
    glLoadIdentity();
    glColor4f(1, 1, 1, 1);
    glDeleteLists(1, 1);

    /* immediate mode (begin/end in list.c, listrl.c, listdraw.c): a quad becomes 2 triangles */
    fake_reset_draw();
    glBegin(GL_QUADS);
    glVertex2f(0, 0); glVertex2f(1, 0); glVertex2f(1, 1); glVertex2f(0, 1);
    glEnd();
    glFlush();
    const fake_draw_t *dr = fake_last_draw();
    snprintf(d, sizeof d, "calls=%d mode=0x%x count=%d vertices=%ld", dr->calls, dr->mode, dr->count, dr->vertices);
    check("immediate_quad", dr->calls == 1 && ((dr->mode == GL_TRIANGLES && dr->count == 6) ||
                                               (dr->mode == GL_TRIANGLE_FAN && dr->count == 4)), d);

    /* a list holding a triangle draws it every time it is called */
    glNewList(2, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    glVertex2f(0, 0); glVertex2f(1, 0); glVertex2f(1, 1);
    glEnd();
    glEndList();
    fake_reset_draw();
    glCallList(2);
    glCallList(2);
    glFlush();
    snprintf(d, sizeof d, "calls=%d mode=0x%x count=%d vertices=%ld", dr->calls, dr->mode, dr->count, dr->vertices);
    check("list_triangle_twice", dr->mode == GL_TRIANGLES && dr->vertices == 6, d);
    glDeleteLists(2, 1);

    /* client arrays (drawing.c) */
    static const GLfloat tri[6] = {0, 0, 1, 0, 0, 1};
    glVertexPointer(2, GL_FLOAT, 0, tri);
    glEnableClientState(GL_VERTEX_ARRAY);
    fake_reset_draw();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableClientState(GL_VERTEX_ARRAY);
    snprintf(d, sizeof d, "calls=%d mode=0x%x count=%d", dr->calls, dr->mode, dr->count);
    check("client_array_draw", dr->calls == 1 && dr->mode == GL_TRIANGLES && dr->count == 3, d);

    /* lighting (light.c): a light position is stored in eye space */
    GLfloat lp[4] = {0, 0, 0, 1}, got[4] = {0};
    glTranslatef(0, 0, -5);
    glLightfv(GL_LIGHT0, GL_POSITION, lp);
    glGetLightfv(GL_LIGHT0, GL_POSITION, got);
    snprintf(d, sizeof d, "%g,%g,%g,%g", got[0], got[1], got[2], got[3]);
    check("light_position_eye_space", got[0] == 0 && got[1] == 0 && got[2] == -5 && got[3] == 1, d);
    glLoadIdentity();

    /* glBitmap (raster.c): set bits are drawn in the current raster color, clear bits transparent */
    static const GLubyte bits[4] = {0xA0, 0, 0, 0}; /* 8x1, unpack alignment 4: pixels 0 and 2 set */
    glViewport(0, 0, 256, 256);
    glColor4f(1, 0, 0, 1);
    glWindowPos2i(0, 0);
    fake_reset_tex_upload();
    glBitmap(8, 1, 0, 0, 0, 0, bits);
    glFlush();
    glColor4f(1, 1, 1, 1);
    snprintf(d, sizeof d, "calls=%d %dx%d fmt=0x%x type=0x%x size=%zu px=%d,%d,%d,%d %d,%d,%d,%d %d,%d,%d,%d",
             u->calls, u->width, u->height, u->format, u->type, u->size, u->data[0], u->data[1], u->data[2],
             u->data[3], u->data[4], u->data[5], u->data[6], u->data[7], u->data[8], u->data[9], u->data[10],
             u->data[11]);
    static const unsigned char opaque_red[4] = {255, 0, 0, 255};
    check("bitmap_upload", u->calls >= 1 && u->width == 8 && u->height == 1 && u->format == GL_RGBA &&
                               u->size == 32 && pixels_are(u, 0, 1, opaque_red) && u->data[7] == 0 &&
                               pixels_are(u, 2, 1, opaque_red) && u->data[15] == 0, d);

    /* glDrawPixels uploads the (converted) pixels to the driver */
    static const unsigned char dp[2 * 2 * 4] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    glWindowPos2i(0, 0);
    fake_reset_tex_upload();
    glDrawPixels(2, 2, GL_RGBA, GL_UNSIGNED_BYTE, dp);
    glFlush();
    snprintf(d, sizeof d, "calls=%d %dx%d fmt=0x%x type=0x%x size=%zu first=%d,%d,%d,%d", u->calls, u->width,
             u->height, u->format, u->type, u->size, u->data[0], u->data[1], u->data[2], u->data[3]);
    check("drawpixels_upload", u->calls >= 1 && u->format == GL_RGBA && u->type == GL_UNSIGNED_BYTE &&
                                   u->size >= 16 && !memcmp(u->data, dp, 16), d);

    printf("summary passed=%d failed=%d\n", passed, failed);
    return failed ? 1 : 0;
}
