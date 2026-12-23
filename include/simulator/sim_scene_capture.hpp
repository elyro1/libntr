#ifndef LIBNTR_SIM_SCENE_CAPTURE_HPP
#define LIBNTR_SIM_SCENE_CAPTURE_HPP

#include <cstdio>
#ifdef SDK_BUILD_NX
#include <glad/glad.h>
#else
#include <simulator/glad/glad.h>
#endif

// A small copy of the 3D scene's color, depth and fog attribute (whose red
// marks sprites while it rains), for puddles to mirror. Two
// texels per DS pixel are plenty for reflections drawn on the DS pixel grid.
class SIMSceneCapture {
    static constexpr int kScale = 2;
    GLuint framebuffer = 0, textures[3] = {};
    int width = 0, height = 0;

    void Create(int w, int h)
    {
        width = w * kScale;
        height = h * kScale;
        GLint active, texture;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        glGenTextures(3, textures);
        for (int i = 0; i < 3; i++) {
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexStorage2D(GL_TEXTURE_2D, 1, i == 1 ? GL_DEPTH24_STENCIL8 : GL_RGBA8, width, height);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, i == 0 ? GL_COLOR_ATTACHMENT0 : i == 1 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, textures[i], 0);
        }
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "Puddle reflections unavailable: framebuffer incomplete\n");
            failed = true;
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        glActiveTexture(active);
    }

    bool failed = false;

public:
    GLuint Color() const { return textures[0]; }
    GLuint Depth() const { return textures[1]; }
    GLuint Sprites() const { return textures[2]; }

    void Destroy()
    {
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(3, textures);
        framebuffer = textures[0] = textures[1] = textures[2] = 0;
    }

    // Copies the scene from the framebuffer it is drawn to. A multisampled one
    // resolves into target first, which the end of the frame overwrites anyway.
    // nativeWidth and nativeHeight are the target's size in DS pixels.
    bool Run(GLuint scene, GLuint target, int nativeWidth, int nativeHeight, int scale)
    {
        if (failed) return false;
        GLint draw, read, drawBuffers[3];
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        glDisable(GL_SCISSOR_TEST);
        if (!framebuffer) Create(nativeWidth, nativeHeight);
        if (!failed) {
            const int w = nativeWidth * scale, h = nativeHeight * scale;
            if (scene != target) {
                glBindFramebuffer(GL_READ_FRAMEBUFFER, scene);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
                for (int i = 0; i < 3; i++) glGetIntegerv(GL_DRAW_BUFFER0 + i, &drawBuffers[i]);
                for (int i = 0; i < 2; i++) {
                    glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
                    const GLenum only[] = { i == 0 ? GLenum(GL_COLOR_ATTACHMENT0) : GLenum(GL_NONE), i == 1 ? GLenum(GL_COLOR_ATTACHMENT1) : GLenum(GL_NONE), GL_NONE };
                    glDrawBuffers(3, only);
                    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT | (i == 0 ? GL_DEPTH_BUFFER_BIT : 0), GL_NEAREST);
                }
                const GLenum restored[] = { (GLenum)drawBuffers[0], (GLenum)drawBuffers[1], (GLenum)drawBuffers[2] };
                glDrawBuffers(3, restored);
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
            for (int i = 0; i < 2; i++) {
                glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
                const GLenum only[] = { i == 0 ? GLenum(GL_COLOR_ATTACHMENT0) : GLenum(GL_NONE), i == 1 ? GLenum(GL_COLOR_ATTACHMENT1) : GLenum(GL_NONE) };
                glDrawBuffers(2, only);
                glBlitFramebuffer(0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, i == 0 ? GL_LINEAR : GL_NEAREST);
            }
            glBlitFramebuffer(0, 0, w, h, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        if (scissor) glEnable(GL_SCISSOR_TEST);
        return !failed;
    }
};

#endif
