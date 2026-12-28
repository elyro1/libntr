#ifndef LIBNTR_SIM_SHADERS_HPP
#define LIBNTR_SIM_SHADERS_HPP

#include <string>

namespace SIM {

extern const char * G3VertexShader;
extern const char * G3FragmentShader;

extern const char * G2VertexShader;
extern const char * G2FragmentShader;

extern const char * BloomVertexShader;
extern const char * BloomFragmentShader;
extern const char * FieldCoverageFragmentShader;

unsigned int BuildProgram(const char *vertex, const char *fragment, std::string &error);

}


#endif
