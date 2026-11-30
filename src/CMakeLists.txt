# ============================================================================
#  Drif — kerne + offentlige biblioteker.
#  libdrifgpu.so.1 : hele driveren (skjult synlighed undtagen drif_* API'en)
#  libEGL.so.1     : egl* + gl* wrappers (linker drifgpu)
#  libGLESv2.so.2  : gl* wrappers (linker drifgpu)
# ============================================================================
set(DRIF_VERSION 0.1.0)

add_library(drifgpu SHARED
  drif/math.hpp
  drif/shader.hpp
  drif/state.hpp
  drif/core_api.h
  drif/shader.cpp
  drif/texture.cpp
  drif/gl_core.cpp
  drif/gl_objs.cpp
  drif/pipeline.cpp
  drif/egl.cpp
)
set_target_properties(drifgpu PROPERTIES
  VERSION ${DRIF_VERSION}
  SOVERSION 1
  OUTPUT_NAME drifgpu
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
target_include_directories(drifgpu PUBLIC
  ${CMAKE_SOURCE_DIR}/include/drif
  ${CMAKE_CURRENT_SOURCE_DIR}
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(drifgpu PRIVATE -Wall -Wextra)
endif()
target_link_libraries(drifgpu PUBLIC ${CMAKE_DL_LIBS} pthread)

add_library(EGL SHARED drif/lib_egl.cpp)
set_target_properties(EGL PROPERTIES VERSION ${DRIF_VERSION} SOVERSION 1 OUTPUT_NAME EGL)
target_include_directories(EGL PRIVATE ${CMAKE_SOURCE_DIR}/include/drif ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(EGL PRIVATE drifgpu)

add_library(GLESv2 SHARED drif/lib_gles2.cpp)
set_target_properties(GLESv2 PROPERTIES VERSION ${DRIF_VERSION} SOVERSION 2 OUTPUT_NAME GLESv2)
target_include_directories(GLESv2 PRIVATE ${CMAKE_SOURCE_DIR}/include/drif ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(GLESv2 PRIVATE drifgpu)

include(GNUInstallDirs)

install(TARGETS drifgpu EGL GLESv2
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

# Offentlige headers installeres i standard-layout (EGL/, GLES2/, GLES3/, KHR/),
# så klienter kan skrive #include <EGL/egl.h> og #include <GLES2/gl2.h>.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/drif/EGL
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  FILES_MATCHING PATTERN "*.h" PATTERN "*.inc")
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/drif/GLES2
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  FILES_MATCHING PATTERN "*.h" PATTERN "*.inc")
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/drif/GLES3
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/drif/KHR
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  FILES_MATCHING PATTERN "*.h")

# Udvikler-symlinks (libEGL.so, libGLESv2.so) til -lEGL/-lGLESv2
install(CODE "
  execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink
    libEGL.so.1 \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/libEGL.so\")
  execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink
    libGLESv2.so.2 \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/libGLESv2.so\")
")
