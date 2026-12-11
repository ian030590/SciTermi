#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <stdbool.h>

bool sciWindowOccluded(GLFWwindow *window) {
    NSWindow *native = glfwGetCocoaWindow(window);
    return (native.occlusionState & NSWindowOcclusionStateVisible) == 0;
}

bool sciWindowComposing(GLFWwindow *window) {
    NSWindow *native = glfwGetCocoaWindow(window);
    id<NSTextInputClient> view = (id)native.contentView;
    return [view hasMarkedText];
}
