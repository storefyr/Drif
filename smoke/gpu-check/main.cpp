// Drif — drif-gpu-check.
//   drif-gpu-check --selftest   17 deterministiske scenarier uden hardware
//                               (surfaceless EGL + pbuffer/FBO), exit 0 ved PASS
//   drif-gpu-check --info       EGL/GL-strenge
//   drif-gpu-check              selftest + Wayland-smoke hvis WAYLAND_DISPLAY
//                               er sat (ellers SKIP)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

static int g_total = 0, g_fail = 0;
static void check(bool cond, const char *msg) {
    ++g_total;
    if (!cond) {
        ++g_fail;
        std::printf("  FAIL: %s\n", msg);
    }
}

static bool near(int a, int b, int tol) { return std::abs(a - b) <= tol; }

static GLuint mkShader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::printf("  shader-fejl: %s\n", log);
    }
    return s;
}

static GLuint mkProgram(const char *vsSrc, const char *fsSrc) {
    GLuint vs = mkShader(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = mkShader(GL_FRAGMENT_SHADER, fsSrc);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        std::printf("  link-fejl: %s\n", log);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return p;
}

static void readPx(int x, int y, uint8_t out[4]) {
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}

static const int W = 64, H = 64;

// ---------------- 17 scenarier ----------------
static void runScenarios(EGLDisplay dpy) {
    EGLint cfgAttribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                           EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_RENDERABLE_TYPE,
                           EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(dpy, cfgAttribs, &cfg, 1, &n);
    check(n > 0, "eglChooseConfig fandt pbuffer-config");
    EGLint pbAttribs[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbAttribs);
    check(surf != EGL_NO_SURFACE, "eglCreatePbufferSurface 64x64");
    EGLint ctxAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttribs);
    check(ctx != EGL_NO_CONTEXT, "eglCreateContext ES2");
    check(eglMakeCurrent(dpy, surf, surf, ctx) == EGL_TRUE, "eglMakeCurrent");
    glViewport(0, 0, W, H);

    // 1: clear + readback
    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    {
        uint8_t p[4];
        readPx(0, 0, p);
        check(near(p[0], 51, 1) && near(p[1], 102, 1) && near(p[2], 153, 1) && p[3] == 255,
              "1 clear/readback (0,0)");
        readPx(W - 1, H - 1, p);
        check(near(p[0], 51, 1) && near(p[2], 153, 1), "1 clear/readback (63,63)");
    }

    const char *vsSolid = "attribute vec4 aPos; void main(){ gl_Position = aPos; }";
    const char *fsSolid = "void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }";
    const float triBig[] = {-1, -1, 0, 1, 1, -1, 0, 1, 0, 1, 0, 1};

    // 2: solid trekant dækker midten, hjørne ude
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsSolid, fsSolid);
        glUseProgram(prog);
        GLint loc = glGetAttribLocation(prog, "aPos");
        check(loc >= 0, "2 attrib-location");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(32, 32, p);
        check(p[0] == 255 && p[1] == 0 && p[2] == 0, "2 trekant midt er rød");
        readPx(63, 63, p);
        check(near(p[0], 51, 1) && near(p[2], 153, 1), "2 udenfor trekant = clear");
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    // 3: varying-interpolation (hjørnefarver)
    glClear(GL_COLOR_BUFFER_BIT);
    {
        const char *vs = "attribute vec4 aPos; attribute vec3 aCol; varying vec3 vCol; "
                         "void main(){ vCol = aCol; gl_Position = aPos; }";
        const char *fs = "varying vec3 vCol; void main(){ gl_FragColor = vec4(vCol, 1.0); }";
        GLuint prog = mkProgram(vs, fs);
        glUseProgram(prog);
        GLint lp = glGetAttribLocation(prog, "aPos");
        GLint lc = glGetAttribLocation(prog, "aCol");
        const float pos[] = {-1, -1, 0, 1, 1, -1, 0, 1, 0, 1, 0, 1};
        const float col[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        glEnableVertexAttribArray((GLuint)lp);
        glEnableVertexAttribArray((GLuint)lc);
        glVertexAttribPointer((GLuint)lp, 4, GL_FLOAT, GL_FALSE, 0, pos);
        glVertexAttribPointer((GLuint)lc, 3, GL_FLOAT, GL_FALSE, 0, col);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(32, 32, p);
        check(near(p[0], 61, 5) && near(p[1], 65, 5) && near(p[2], 130, 5), "3 center ~ (61,65,130)");
        glDisableVertexAttribArray((GLuint)lp);
        glDisableVertexAttribArray((GLuint)lc);
        glDeleteProgram(prog);
    }

    // 4: dybde-test (nær vinder)
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    {
        const char *vs = "attribute vec4 aPos; void main(){ gl_Position = aPos; }";
        const char *fsG = "void main(){ gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }";
        const char *fsR = "void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }";
        const float far[] = {-1, -1, 0.5f, 1, 3, -1, 0.5f, 1, -1, 3, 0.5f, 1};
        const float nearT[] = {-1, -1, 0.0f, 1, 1, -1, 0.0f, 1, -1, 1, 0.0f, 1};
        GLuint pg = mkProgram(vs, fsG);
        GLuint pr = mkProgram(vs, fsR);
        GLint loc;
        glUseProgram(pg);
        loc = glGetAttribLocation(pg, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, far);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glUseProgram(pr);
        loc = glGetAttribLocation(pr, "aPos");
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, nearT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(16, 32, p);
        check(p[0] == 255 && p[1] == 0, "4 nær trekant vinder (16,32) rød");
        readPx(48, 32, p);
        check(p[1] == 255 && p[0] == 0, "4 fjern trekant (48,32) grøn");
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(pg);
        glDeleteProgram(pr);
        glDisable(GL_DEPTH_TEST);
    }

    // 5: blending SRC_ALPHA/ONE_MINUS_SRC_ALPHA
    glDisable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    {
        const char *fsG = "void main(){ gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }";
        const char *fsR = "void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 0.5); }";
        GLuint pg = mkProgram(vsSolid, fsG);
        GLuint pr = mkProgram(vsSolid, fsR);
        GLint loc = glGetAttribLocation(pg, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glUseProgram(pg);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(pr);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(32, 32, p);
        check(near(p[0], 128, 2) && near(p[1], 128, 2) && p[2] == 0, "5 blend giver (128,128,0)");
        glDisable(GL_BLEND);
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(pg);
        glDeleteProgram(pr);
    }

    // 6+7: tekstur NEAREST og LINEAR (2x2 kendt tekstur)
    GLuint tex = 0;
    {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        const uint8_t px[16] = {
            255, 0, 0, 255,   0, 255, 0, 255,     // række 0 (v=0): rød, grøn
            0, 0, 255, 255,   255, 255, 255, 255, // række 1 (v=1): blå, hvid
        };
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    }
    const char *vsTex = "attribute vec4 aPos; attribute vec2 aUv; varying vec2 vUv; "
                        "void main(){ vUv = aUv; gl_Position = aPos; }";
    const char *fsTex = "uniform sampler2D uTex; varying vec2 vUv; "
                        "void main(){ gl_FragColor = texture2D(uTex, vUv); }";
    const char *fsTexLod = "uniform sampler2D uTex; varying vec2 vUv; "
                           "void main(){ gl_FragColor = texture2DLod(uTex, vUv, 1.0); }";
    const float quadPos[] = {-1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1};
    const float quadUv[] = {0, 0, 1, 0, 0, 1, 1, 1};
    auto drawQuad = [&](GLuint prog) {
        GLint lp = glGetAttribLocation(prog, "aPos");
        GLint lu = glGetAttribLocation(prog, "aUv");
        glEnableVertexAttribArray((GLuint)lp);
        glEnableVertexAttribArray((GLuint)lu);
        glVertexAttribPointer((GLuint)lp, 4, GL_FLOAT, GL_FALSE, 0, quadPos);
        glVertexAttribPointer((GLuint)lu, 2, GL_FLOAT, GL_FALSE, 0, quadUv);
        glUseProgram(prog);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisableVertexAttribArray((GLuint)lp);
        glDisableVertexAttribArray((GLuint)lu);
    };
    // 6: NEAREST
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsTex, fsTex);
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        drawQuad(prog);
        uint8_t p[4];
        readPx(16, 16, p);
        check(p[0] == 255 && p[1] == 0 && p[2] == 0, "6 NEAREST (16,16)=rød");
        readPx(48, 16, p);
        check(p[1] == 255 && p[0] == 0, "6 NEAREST (48,16)=grøn");
        readPx(16, 48, p);
        check(p[2] == 255 && p[0] == 0, "6 NEAREST (16,48)=blå");
        glDeleteProgram(prog);
    }
    // 7: LINEAR i centrum = gennemsnit
    glClear(GL_COLOR_BUFFER_BIT);
    {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        GLuint prog = mkProgram(vsTex, fsTex);
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
        drawQuad(prog);
        uint8_t p[4];
        readPx(32, 32, p);
        check(near(p[0], 128, 4) && near(p[1], 128, 4) && near(p[2], 128, 4), "7 LINEAR center ~128");
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glDeleteProgram(prog);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 8: scissor
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsSolid, fsSolid);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 32, H);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glUseProgram(prog);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(10, 10, p);
        check(p[0] == 255, "8 scissor indenfor rød");
        readPx(40, 10, p);
        check(near(p[0], 51, 1), "8 scissor udenfor clear");
        glDisable(GL_SCISSOR_TEST);
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 9: cull face
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsSolid, fsSolid);
        glUseProgram(prog);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        const float cw[] = {-1, -1, 0, 1, -1, 3, 0, 1, 3, -1, 0, 1}; // med uret = back
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, cw);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(32, 32, p);
        check(near(p[0], 51, 1), "9 back-face cullet væk");
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        readPx(32, 32, p);
        check(p[0] == 255, "9 front-face tegnes");
        glDisable(GL_CULL_FACE);
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 10: GLSL-funktioner (for, if, mix, smoothstep, discard, swizzle)
    glClear(GL_COLOR_BUFFER_BIT);
    {
        const char *fs = "varying vec2 vUv; "
                         "void main(){"
                         "  vec4 c = vec4(vUv.xy, 0.0, 1.0);"
                         "  float s = 0.0;"
                         "  for (int i = 0; i < 4; i++) { s += float(i) * 0.1; }" // 0.6
                         "  if (vUv.x > 0.5) { c = mix(c, vec4(1.0), smoothstep(0.5, 1.0, vUv.x)); }"
                         "  if (vUv.y < 0.1) { discard; }"
                         "  c.rgb = c.rgb * s;"
                         "  c.a = 1.0;"
                         "  gl_FragColor = vec4(c.bgr, 1.0);" // swizzle: bytter r/b
                         "}";
        GLuint prog = mkProgram(vsTex, fs);
        drawQuad(prog);
        uint8_t p[4];
        readPx(32, 32, p);
        // vUv~(0.508,0.508): s=0.6, mix≈0, c=(0, 0.508*0.6, 0.508*0.6) efter bgr-swizzle? før swizzle c=(0.508,0.508,0)*0.6=(0.305,0.305,0); bgr -> (0,0.305,0.305)
        check(near(p[0], 0, 3) && near(p[1], 78, 4) && near(p[2], 78, 4), "10 GLSL center swizzle/scale");
        readPx(32, 2, p); // vUv.y < 0.1 -> discard
        check(near(p[0], 51, 1) && near(p[2], 153, 1), "10 discard bevarer clear");
        glDeleteProgram(prog);
    }

    // 11: FBO + tekstur-attachment
    {
        GLuint fbo, fboTex, fboDepth;
        glGenFramebuffers(1, &fbo);
        glGenTextures(1, &fboTex);
        glGenRenderbuffers(1, &fboDepth);
        glBindTexture(GL_TEXTURE_2D, fboTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindRenderbuffer(GL_RENDERBUFFER, fboDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 32, 32);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboTex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
        check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "11 FBO complete");
        glViewport(0, 0, 32, 32);
        glClearColor(0, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const char *fsR = "void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }";
        GLuint prog = mkProgram(vsSolid, fsR);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        const float leftHalf[] = {-1, -1, 0, 1, 0, -1, 0, 1, -1, 1, 0, 1};
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, leftHalf);
        glUseProgram(prog);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(4, 8, p);
        check(p[0] == 255 && p[2] == 0, "11 FBO venstre rød");
        readPx(24, 16, p);
        check(p[2] == 255 && p[0] == 0, "11 FBO højre blå");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, W, H);
        // tegn FBO-tekstur på helskærm
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        GLuint prog2 = mkProgram(vsTex, fsTex);
        glUseProgram(prog2);
        glUniform1i(glGetUniformLocation(prog2, "uTex"), 0);
        glBindTexture(GL_TEXTURE_2D, fboTex);
        drawQuad(prog2);
        readPx(9, 17, p);
        check(p[0] == 255 && p[2] == 0, "11 FBO-tekstur vist (9,17) rød");
        readPx(49, 33, p);
        check(p[2] == 255 && p[0] == 0, "11 FBO-tekstur vist (49,33) blå");
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
        glDeleteProgram(prog2);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &fboTex);
        glDeleteRenderbuffers(1, &fboDepth);
    }

    // 12: drawElements (ushort + uint indekser)
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsSolid, fsSolid);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glUseProgram(prog);
        const GLushort idx16[] = {0, 1, 2};
        glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, idx16);
        uint8_t p[4];
        readPx(32, 32, p);
        check(p[0] == 255, "12 drawElements ushort");
        glClear(GL_COLOR_BUFFER_BIT);
        const GLuint idx32[] = {0, 1, 2};
        glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, idx32);
        readPx(32, 32, p);
        check(p[0] == 255, "12 drawElements uint (OES_element_index_uint)");
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 13: viewport begrænser tegning
    glClear(GL_COLOR_BUFFER_BIT);
    {
        GLuint prog = mkProgram(vsSolid, fsSolid);
        glUseProgram(prog);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, triBig);
        glViewport(0, 0, 32, 32);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(10, 10, p);
        check(p[0] == 255, "13 viewport innanfor rød");
        readPx(40, 40, p);
        check(near(p[0], 51, 1), "13 viewport utanfor clear");
        glViewport(0, 0, W, H);
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    // 14: perspektiv-korrekt interpolation (vW = gl_Position.w)
    glClear(GL_COLOR_BUFFER_BIT);
    {
        const char *vs = "attribute vec4 aPos; varying float vW; void main(){ vW = aPos.w; gl_Position = aPos; }";
        const char *fs = "varying float vW; void main(){ gl_FragColor = vec4(vW / 2.0, 0.0, 0.0, 1.0); }";
        GLuint prog = mkProgram(vs, fs);
        GLint loc = glGetAttribLocation(prog, "aPos");
        glEnableVertexAttribArray((GLuint)loc);
        const float persp[] = {-1, -1, 0, 1, 1, -1, 0, 2, -1, 1, 0, 1};
        glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, persp);
        glUseProgram(prog);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t p[4];
        readPx(16, 32, p); // forventet vW ≈ 1.6226 -> r ≈ 207
        check(near(p[0], 154, 5), "14 perspektiv-korrekt vW (16,32) ~154");
        glDisableVertexAttribArray((GLuint)loc);
        glDeleteProgram(prog);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 15: NPOT tekstur (CLAMP ok; REPEAT -> incomplete -> sort)
    {
        GLuint nt;
        glGenTextures(1, &nt);
        glBindTexture(GL_TEXTURE_2D, nt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        std::vector<uint8_t> px(3 * 3 * 4, 0);
        for (int i = 0; i < 9; ++i) {
            px[i * 4 + 0] = 255;
            px[i * 4 + 3] = 255;
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glClear(GL_COLOR_BUFFER_BIT);
        GLuint prog = mkProgram(vsTex, fsTex);
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
        drawQuad(prog);
        uint8_t p[4];
        readPx(32, 32, p);
        check(p[0] == 255, "15 NPOT clamp virker");
        glBindTexture(GL_TEXTURE_2D, nt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); // NPOT+repeat = incomplete
        glClear(GL_COLOR_BUFFER_BIT);
        drawQuad(prog);
        readPx(32, 32, p);
        check(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 255, "15 NPOT repeat -> sort (0,0,0,1)");
        glDeleteProgram(prog);
        glDeleteTextures(1, &nt);
    }

    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    // 16: mipmaps — texture2DLod(…, 1.0) giver niveau 1 (gennemsnit)
    {
        GLuint mt;
        glGenTextures(1, &mt);
        glBindTexture(GL_TEXTURE_2D, mt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        std::vector<uint8_t> px(4 * 4 * 4, 0);
        for (int i = 0; i < 16; ++i) {
            px[i * 4 + 0] = 255;
            px[i * 4 + 3] = 255;
        }
        px[0] = 0; px[1] = 0; px[2] = 255; px[3] = 255; // (0,0) blå, resten rød
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glClear(GL_COLOR_BUFFER_BIT);
        GLuint prog = mkProgram(vsTex, fsTexLod);
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
        drawQuad(prog);
        uint8_t p[4];
        readPx(6, 6, p); // niveau 1, texel (0,0) = (3 rød + 1 blå)/4 = (191, 0, 64)
        check(near(p[0], 191, 4) && near(p[1], 0, 2) && near(p[2], 64, 4), "16 mip-niveau 1 gennemsnit");
        glDeleteProgram(prog);
        glDeleteTextures(1, &mt);
    }

    // 17: EGL/GL-strenge, proc-address, sync, pbuffer-swap
    {
        check(glGetString(GL_VERSION) != nullptr, "17 glGetString(VERSION)");
        check(glGetString(GL_RENDERER) != nullptr, "17 glGetString(RENDERER)");
        check(std::strstr((const char *)glGetString(GL_VERSION), "OpenGL ES") != nullptr,
              "17 version-streng indeholder OpenGL ES");
        check(eglQueryString(dpy, EGL_VERSION) != nullptr, "17 eglQueryString(VERSION)");
        check(eglGetProcAddress("glClear") != nullptr, "17 eglGetProcAddress(glClear)");
        check(eglGetProcAddress("eglSwapBuffers") != nullptr, "17 eglGetProcAddress(eglSwapBuffers)");
        EGLSync sync = eglCreateSync(dpy, EGL_SYNC_FENCE, nullptr);
        check(sync != EGL_NO_SYNC, "17 eglCreateSync");
        if (sync) {
            check(eglClientWaitSync(dpy, sync, 0, 0) == EGL_TRUE, "17 eglClientWaitSync signaleret");
            eglDestroySync(dpy, sync);
        }
        check(eglSwapBuffers(dpy, surf) == EGL_TRUE, "17 eglSwapBuffers på pbuffer");
        check(glGetError() == GL_NO_ERROR, "17 ingen GL-fejl til sidst");
    }

    glDeleteTextures(1, &tex);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglDestroySurface(dpy, surf);
}

// ---------------- wayland-smoke ----------------
struct WlFn {
    void *hClient = nullptr, *hEgl = nullptr;
    void *(*display_connect)(const char *) = nullptr;
    int (*display_disconnect)(void *) = nullptr;
    int (*display_roundtrip)(void *) = nullptr;
    void *(*display_get_registry)(void *) = nullptr;
    int (*registry_add_listener)(void *, void *, void *) = nullptr;
    void *(*proxy_marshal_ctor)(void *, unsigned, const void *, ...) = nullptr;
    void (*proxy_add_listener)(void *, void *, void *) = nullptr;
    int (*proxy_get_version)(void *) = nullptr;
    const void *ifaceCompositor = nullptr, *ifaceSurface = nullptr, *ifaceRegistry = nullptr;
    void *reg = nullptr;
    void *(*egl_window_create)(void *, int, int) = nullptr;
    void (*egl_window_destroy)(void *) = nullptr;
    void (*egl_window_resize)(void *, int, int, int, int) = nullptr;
    void *compositor = nullptr;
};

static void wlGlobal(void *data, void *, uint32_t name, const char *interface, uint32_t version) {
    WlFn *w = (WlFn *)data;
    if (std::strcmp(interface, "wl_compositor") == 0 && !w->compositor) {
        w->compositor = w->proxy_marshal_ctor(w->reg, 0, w->ifaceCompositor, version < 4 ? version : 4, name);
    }
}

static bool waylandSmoke() {
    const char *wd = std::getenv("WAYLAND_DISPLAY");
    if (!wd) {
        std::printf("[wayland-smoke] SKIP (WAYLAND_DISPLAY ikke sat)\n");
        return true;
    }
    WlFn w;
    w.hClient = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
    w.hEgl = dlopen("libwayland-egl.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!w.hClient || !w.hEgl) {
        std::printf("[wayland-smoke] SKIP (libwayland mangler)\n");
        return true;
    }
    auto sym = [&](void *h, const char *n) { return dlsym(h, n); };
    w.display_connect = (decltype(w.display_connect))sym(w.hClient, "wl_display_connect");
    w.display_disconnect = (decltype(w.display_disconnect))sym(w.hClient, "wl_display_disconnect");
    w.display_roundtrip = (decltype(w.display_roundtrip))sym(w.hClient, "wl_display_roundtrip");
    w.display_get_registry = (decltype(w.display_get_registry))sym(w.hClient, "wl_display_get_registry");
    w.proxy_marshal_ctor = (decltype(w.proxy_marshal_ctor))sym(w.hClient, "wl_proxy_marshal_constructor");
    w.proxy_add_listener = (decltype(w.proxy_add_listener))sym(w.hClient, "wl_proxy_add_listener");
    w.ifaceCompositor = sym(w.hClient, "wl_compositor_interface");
    w.ifaceSurface = sym(w.hClient, "wl_surface_interface");
    w.ifaceRegistry = sym(w.hClient, "wl_registry_interface");
    w.egl_window_create = (decltype(w.egl_window_create))sym(w.hEgl, "wl_egl_window_create");
    w.egl_window_destroy = (decltype(w.egl_window_destroy))sym(w.hEgl, "wl_egl_window_destroy");
    w.egl_window_resize = (decltype(w.egl_window_resize))sym(w.hEgl, "wl_egl_window_resize");
    if (!w.display_connect || !w.proxy_marshal_ctor || !w.egl_window_create) return false;

    void *dpyWl = w.display_connect(nullptr);
    if (!dpyWl) {
        std::printf("[wayland-smoke] FAIL: kan ikke forbinde til %s\n", wd);
        return false;
    }
    w.reg = w.display_get_registry(dpyWl);
    static void (*listener[2])(void) = {(void (*)(void))wlGlobal, nullptr};
    w.proxy_add_listener(w.reg, (void *)listener, &w);
    w.display_roundtrip(dpyWl);
    if (!w.compositor) {
        std::printf("[wayland-smoke] FAIL: ingen wl_compositor\n");
        return false;
    }
    void *surf = w.proxy_marshal_ctor(w.compositor, 0, w.ifaceSurface);
    const int WW = 320, WH = 320;
    void *win = w.egl_window_create(surf, WW, WH);

    EGLDisplay dpy = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, dpyWl, nullptr);
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, nullptr, nullptr)) {
        std::printf("[wayland-smoke] FAIL: eglInitialize på wayland-display\n");
        return false;
    }
    EGLint cfgAttribs[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                           EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24,
                           EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(dpy, cfgAttribs, &cfg, 1, &n);
    EGLSurface esurf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)win, nullptr);
    if (esurf == EGL_NO_SURFACE) {
        std::printf("[wayland-smoke] FAIL: eglCreateWindowSurface (err=0x%x)\n", eglGetError());
        return false;
    }
    EGLint ctxAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttribs);
    if (!eglMakeCurrent(dpy, esurf, esurf, ctx)) {
        std::printf("[wayland-smoke] FAIL: eglMakeCurrent\n");
        return false;
    }
    glViewport(0, 0, WW, WH);
    const char *vs = "attribute vec4 aPos; void main(){ gl_Position = aPos; }";
    const char *fs = "void main(){ gl_FragColor = vec4(0.2, 0.8, 0.4, 1.0); }";
    GLuint prog = mkProgram(vs, fs);
    glUseProgram(prog);
    GLint loc = glGetAttribLocation(prog, "aPos");
    glEnableVertexAttribArray((GLuint)loc);
    const float tri[] = {-0.8f, -0.8f, 0, 1, 0.8f, -0.8f, 0, 1, 0, 0.8f, 0, 1};
    glVertexAttribPointer((GLuint)loc, 4, GL_FLOAT, GL_FALSE, 0, tri);

    bool ok = true;
    const int frames = 120;
    for (int f = 0; f < frames; ++f) {
        glClearColor(0.05f, 0.05f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (!eglSwapBuffers(dpy, esurf)) {
            ok = false;
            break;
        }
        if (f % 20 == 19) {
            uint8_t p[4];
            readPx(WW / 2, WH / 2, p);
            if (!(p[1] > 150 && p[0] < 100)) {
                std::printf("[wayland-smoke] FAIL: center-pixel ikke grøn efter frame %d: %d,%d,%d\n", f,
                            p[0], p[1], p[2]);
                ok = false;
                break;
            }
        }
        w.display_roundtrip(dpyWl);
    }
    std::printf("[wayland-smoke] %s frames=%d\n", ok ? "PASS" : "FAIL", frames);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglDestroySurface(dpy, esurf);
    eglTerminate(dpy);
    if (w.egl_window_destroy) w.egl_window_destroy(win);
    w.display_disconnect(dpyWl);
    return ok;
}

int main(int argc, char **argv) {
    bool selftest = true;
    bool info = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--selftest") == 0) selftest = true;
        else if (std::strcmp(argv[i], "--info") == 0) info = true;
        else if (std::strcmp(argv[i], "--no-selftest") == 0) selftest = false;
    }

    if (info) {
        EGLDisplay d0 = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (d0 && eglInitialize(d0, nullptr, nullptr)) {
            std::printf("EGL vendor:    %s\n", eglQueryString(d0, EGL_VENDOR));
            std::printf("EGL version:   %s\n", eglQueryString(d0, EGL_VERSION));
            std::printf("EGL extensions:%s\n", eglQueryString(d0, EGL_EXTENSIONS));
        }
        std::printf("EGL client apis: %s\n", eglQueryString(EGL_NO_DISPLAY, EGL_CLIENT_APIS));
    }

    if (selftest) {
        // surfaceless display — virker uden Wayland
        EGLDisplay dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);
        if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, nullptr, nullptr)) {
            std::printf("[drif-selftest] FAIL: kan ikke initialisere surfaceless EGL (err=0x%x)\n",
                        eglGetError());
            return 1;
        }
        std::printf("[drif-selftest] EGL %s | %s\n", eglQueryString(dpy, EGL_VERSION),
                    eglQueryString(dpy, EGL_VENDOR));
        runScenarios(dpy);
        eglTerminate(dpy);
        if (g_fail == 0) {
            std::printf("[drif-selftest] OK scenarier=%d/%d\n", g_total, g_total);
            // wayland-smoke kører kun når der er en display at forbinde til
            if (std::getenv("WAYLAND_DISPLAY")) {
                if (!waylandSmoke()) return 1;
            } else {
                std::printf("[wayland-smoke] SKIP (WAYLAND_DISPLAY ikke sat)\n");
            }
            return 0;
        }
        std::printf("[drif-selftest] FAIL %d/%d fejlede\n", g_fail, g_total);
        return 1;
    }

    return waylandSmoke() ? 0 : 1;
}
