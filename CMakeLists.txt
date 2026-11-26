cmake_minimum_required(VERSION 3.25)
project(ultracap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SDL3 REQUIRED CONFIG)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_program(GLSLANG_VALIDATOR NAMES glslangValidator REQUIRED)

pkg_check_modules(VULKAN_LOADER REQUIRED IMPORTED_TARGET vulkan)
find_library(VULKAN_LIBRARY NAMES vulkan REQUIRED)

include(FetchContent)
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.93.0
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

FetchContent_Declare(
  vulkan_headers
  GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
  GIT_TAG v1.4.363
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(vulkan_headers)

find_path(LIBUDEV_INCLUDE_DIR NAMES libudev.h)
find_library(LIBUDEV_LIBRARY NAMES udev)
if(LIBUDEV_INCLUDE_DIR AND LIBUDEV_LIBRARY)
  set(ULTRACAP_HAVE_UDEV 1)
  message(STATUS "libudev found; using device add/remove events")
else()
  message(STATUS "libudev not found; falling back to /dev/video polling")
endif()

option(ULTRACAP_ENABLE_MJPEG "Enable libjpeg-turbo MJPEG fallback" ON)
if(ULTRACAP_ENABLE_MJPEG)
  find_path(TURBOJPEG_INCLUDE_DIR turbojpeg.h)
  find_library(TURBOJPEG_LIBRARY NAMES turbojpeg)
  if(NOT TURBOJPEG_INCLUDE_DIR OR NOT TURBOJPEG_LIBRARY)
    set(ULTRACAP_ENABLE_MJPEG OFF)
    message(STATUS "libjpeg-turbo not found; MJPEG fallback disabled")
  endif()
endif()

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GENERATED_DIR}")

function(compile_shader source output symbol)
  set(spv "${GENERATED_DIR}/${symbol}.spv")
  set(header "${GENERATED_DIR}/${symbol}.h")
  add_custom_command(
    OUTPUT "${spv}"
    COMMAND "${GLSLANG_VALIDATOR}" --target-env vulkan1.3 -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${source}" -o "${spv}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${source}"
    COMMENT "Compiling ${source} to SPIR-V"
    VERBATIM
  )
  add_custom_command(
    OUTPUT "${header}"
    COMMAND "${CMAKE_COMMAND}"
      -DINPUT=${spv} -DOUTPUT=${header} -DSYMBOL=${symbol}
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_spv.cmake"
    DEPENDS "${spv}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_spv.cmake"
    COMMENT "Embedding ${symbol}.spv"
    VERBATIM
  )
  set(${output} "${header}" PARENT_SCOPE)
endfunction()

compile_shader(yuv_to_rgb.comp YUV_HEADER yuv_to_rgb_spv)
compile_shader(blit.vert VERT_HEADER blit_vert_spv)
compile_shader(blit.frag FRAG_HEADER blit_frag_spv)
compile_shader(pattern.frag PATTERN_HEADER pattern_frag_spv)
add_custom_target(ultracap_shaders DEPENDS
  "${YUV_HEADER}" "${VERT_HEADER}" "${FRAG_HEADER}" "${PATTERN_HEADER}")

add_library(imgui_lib STATIC
  "${imgui_SOURCE_DIR}/imgui.cpp"
  "${imgui_SOURCE_DIR}/imgui_draw.cpp"
  "${imgui_SOURCE_DIR}/imgui_tables.cpp"
  "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp"
)
target_include_directories(imgui_lib PUBLIC
  "${imgui_SOURCE_DIR}"
  "${imgui_SOURCE_DIR}/backends"
  "${vulkan_headers_SOURCE_DIR}/include"
)
target_link_libraries(imgui_lib PUBLIC SDL3::SDL3)

add_executable(ultracap
  src/main.cpp
  src/Config.cpp
  src/Stats.h
  src/FramePool.h
  src/V4L2Capture.cpp
  src/DeviceMonitor.cpp
  src/VulkanRenderer.cpp
  src/AudioPassthrough.cpp
  src/Ui.cpp
  "${YUV_HEADER}"
  "${VERT_HEADER}"
  "${FRAG_HEADER}"
  "${PATTERN_HEADER}"
)
add_dependencies(ultracap ultracap_shaders)

target_include_directories(ultracap PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${vulkan_headers_SOURCE_DIR}/include"
  "${GENERATED_DIR}"
)
target_compile_definitions(ultracap PRIVATE ULTRACAP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(ULTRACAP_ENABLE_MJPEG)
  target_compile_definitions(ultracap PRIVATE ULTRACAP_WITH_MJPEG=1)
endif()
if(ULTRACAP_HAVE_UDEV)
  target_compile_definitions(ultracap PRIVATE ULTRACAP_HAVE_UDEV=1)
  target_include_directories(ultracap PRIVATE "${LIBUDEV_INCLUDE_DIR}")
endif()

target_link_libraries(ultracap PRIVATE
  SDL3::SDL3
  PkgConfig::VULKAN_LOADER
  Threads::Threads
  imgui_lib
)
if(ULTRACAP_ENABLE_MJPEG)
  target_include_directories(ultracap PRIVATE "${TURBOJPEG_INCLUDE_DIR}")
  target_link_libraries(ultracap PRIVATE "${TURBOJPEG_LIBRARY}")
endif()
if(ULTRACAP_HAVE_UDEV)
  target_link_libraries(ultracap PRIVATE "${LIBUDEV_LIBRARY}")
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/assets/fonts")
foreach(font IN ITEMS Inter.ttf JetBrainsMono-Regular.ttf Inter-OFL.txt JetBrainsMono-OFL.txt)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/${font}")
    configure_file(
      "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/${font}"
      "${CMAKE_CURRENT_BINARY_DIR}/assets/fonts/${font}"
      COPYONLY
    )
  endif()
endforeach()

install(TARGETS ultracap RUNTIME DESTINATION bin)
