cmake_minimum_required(VERSION 3.15)
project(EmotionGLDemo)

set(CMAKE_CXX_STANDARD 17)

# --- Find packages ---
find_package(OpenCV REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(OpenGL REQUIRED)
find_package(assimp REQUIRED)   # <-- add this

# --- Include directories ---
include_directories(
    ${OpenCV_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ASSIMP_INCLUDE_DIR}        # include Assimp headers
)

# --- Build executable ---
add_executable(EmotionGLDemo
    src/main.cpp
    src/glad.c
)

# --- Link libraries ---
target_link_libraries(EmotionGLDemo
    PRIVATE
    ${OpenCV_LIBS}
    glfw
    glm::glm
    OpenGL::GL
    assimp::assimp              # <-- link Assimp
)
	