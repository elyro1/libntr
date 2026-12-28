#include <nitro.h>
#include <simulator/g3_handler.h>
#include <simulator/sim_shaders.hpp>
#ifdef SDK_BUILD_NX
#include <glad/glad.h>
#else
#include <simulator/glad/glad.h>
#endif

//Shader
namespace SIM {

const char * G3VertexShader =
#include "shaders/g3_vertex.glsl"
;

const char * G3FragmentShader = 
#include "shaders/g3_fragment.glsl"
;

const char * G2VertexShader = 
#include "shaders/g2_vertex.glsl"
;

const char * G2FragmentShader =
#include "shaders/g2_fragment.glsl"
;

const char * BloomVertexShader =
#include "shaders/bloom_vertex.glsl"
;

const char * BloomFragmentShader =
#include "shaders/bloom_fragment.glsl"
;

const char * FieldCoverageFragmentShader =
#include "shaders/field_coverage_fragment.glsl"
;

unsigned int BuildProgram(const char *vertex, const char *fragment, std::string &error)
{
    GLuint program = glCreateProgram();
    if (!program) {
        error = "Could not create an OpenGL program";
        return 0;
    }
    char log[4096] = {};
    GLint ok = GL_FALSE;
    const GLenum types[] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
    const char *sources[] = { vertex, fragment };
    for (int i = 0; i < 2; ++i) {
        GLuint shader = glCreateShader(types[i]);
        if (!shader) {
            error = "Could not create an OpenGL shader";
            glDeleteProgram(program);
            return 0;
        }
        glShaderSource(shader, 1, &sources[i], nullptr);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok) glAttachShader(program, shader);
        else glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        glDeleteShader(shader);
        if (!ok) {
            error = std::string(i ? "Fragment compile failed: " : "Vertex compile failed: ") + log;
            glDeleteProgram(program);
            return 0;
        }
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        error = std::string("Link failed: ") + log;
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

}

