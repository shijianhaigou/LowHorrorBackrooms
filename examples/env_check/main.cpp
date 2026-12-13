// 环境验证程序（来自课程"环境搭建.docx"提供的 main.cpp）
// 成功时会弹出一个黑色背景的窗口；这里额外打印 OpenGL 的版本/渲染器信息，
// 并在约 2 秒后自动退出，方便确认环境配置成功。
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <cstdio>

void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    glViewport(0, 0, width, height);
}

void processInput(GLFWwindow* window)
{
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        glfwSetWindowShouldClose(window, true);
}

int main()
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(800, 600, "LearnOpenGL", NULL, NULL);
    if (window == NULL)
    {
        printf("Failed to create GLFW window\n");
        glfwTerminate();
        return -1;
    }
    glfwMakeContextCurrent(window);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        printf("Failed to initialize GLAD\n");
        return -1;
    }

    printf("GL_VERSION  : %s\n", (const char*)glGetString(GL_VERSION));
    printf("GL_RENDERER : %s\n", (const char*)glGetString(GL_RENDERER));
    printf("GL_VENDOR   : %s\n", (const char*)glGetString(GL_VENDOR));
    fflush(stdout);

    glViewport(0, 0, 800, 600);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);

    double t0 = glfwGetTime();
    while (!glfwWindowShouldClose(window))
    {
        processInput(window);

        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        glfwSwapBuffers(window);
        glfwPollEvents();

        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS || glfwGetTime() - t0 > 2.0)
            glfwSetWindowShouldClose(window, true);
    }

    glfwTerminate();
    printf("env_check OK\n");
    return 0;
}
