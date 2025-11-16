#include <iostream>
#include <iomanip>
#include <opencv2/opencv.hpp>
#include <opencv2/dnn.hpp>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <cmath>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>

const char* vertexShaderSource = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoords;
out vec3 FragPos;
out vec3 Normal;
out vec2 TexCoords;
uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
void main() {
    FragPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(transpose(inverse(model))) * aNormal;
    TexCoords = aTexCoords;
    gl_Position = projection * view * vec4(FragPos, 1.0);
})";

const char* fragmentShaderSource = R"(#version 330 core
out vec4 FragColor;
in vec3 FragPos;
in vec3 Normal;
in vec2 TexCoords;
uniform vec3 faceColor;
uniform vec3 lightPos;
uniform vec3 viewPos;
uniform vec3 lightColor;
void main() {
    float ambientStrength = 0.3;
    vec3 ambient = ambientStrength * lightColor;
    vec3 norm = normalize(Normal);
    vec3 lightDir = normalize(lightPos - FragPos);
    float diff = max(dot(norm, lightDir), 0.0);
    vec3 diffuse = diff * lightColor;
    float specularStrength = 0.5;
    vec3 viewDir = normalize(viewPos - FragPos);
    vec3 reflectDir = reflect(-lightDir, norm);
    float spec = pow(max(dot(viewDir, reflectDir), 0.0), 32);
    vec3 specular = specularStrength * spec * lightColor;
    vec3 result = (ambient + diffuse + specular) * faceColor;
    FragColor = vec4(result, 1.0);
})";

GLuint compileShader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    int success;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if(!success){
        char info[512];
        glGetShaderInfoLog(shader, 512, nullptr, info);
        std::cerr << "Shader compilation error: " << info << "\n";
    }
    return shader;
}

GLuint createShaderProgram() {
    GLuint vertex = compileShader(GL_VERTEX_SHADER, vertexShaderSource);
    GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentShaderSource);
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    int success;
    glGetProgramiv(program, GL_LINK_STATUS, &success);
    if(!success){
        char info[512];
        glGetProgramInfoLog(program, 512, nullptr, info);
        std::cerr << "Program link error: " << info << "\n";
    }
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

struct Color { float r, g, b; };

std::vector<float> softmax(const std::vector<float>& logits, float temperature = 0.5f) {
    float maxLogit = *std::max_element(logits.begin(), logits.end());
    std::vector<float> probs(logits.size());
    float sum = 0.0f;
    for(size_t i = 0; i < logits.size(); i++) {
        probs[i] = std::exp((logits[i] - maxLogit) / temperature);
        sum += probs[i];
    }
    for(auto& p : probs) p /= sum;
    return probs;
}

Color getColorFromEmotion(const std::vector<float>& probs) {
    int idx = std::max_element(probs.begin(), probs.end()) - probs.begin();
    switch(idx) {
        case 0: return {0.9f, 0.8f, 0.7f};
        case 1: return {1.0f, 0.9f, 0.3f};
        case 2: return {1.0f, 0.6f, 0.3f};
        case 3: return {0.3f, 0.4f, 0.8f};
        case 4: return {0.9f, 0.2f, 0.2f};
        case 5: return {0.5f, 0.3f, 0.5f};
        case 6: return {0.4f, 0.8f, 0.8f};
        case 7: return {0.7f, 0.5f, 0.3f};
        default: return {0.9f, 0.8f, 0.7f};
    } 
}

Color smoothColor(Color current, Color target, float alpha) {
    return {
        current.r + alpha * (target.r - current.r),
        current.g + alpha * (target.g - current.g),
        current.b + alpha * (target.b - current.b)
    };
}

struct HeadPose {
    float x = 0.0f;
    float y = 0.0f;
    float scale = 1.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    void smoothUpdate(const HeadPose& target, float alpha) {
        x += alpha * (target.x - x);
        y += alpha * (target.y - y);
        scale += alpha * (target.scale - scale);
        yaw += alpha * (target.yaw - yaw);
        pitch += alpha * (target.pitch - pitch);
    }
};

struct Vertex {
    glm::vec3 Position;
    glm::vec3 Normal;
    glm::vec2 TexCoords;
};

class Mesh {
public:
    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;
    GLuint VAO, VBO, EBO;
    void Setup() {
        glGenVertexArrays(1, &VAO);
        glGenBuffers(1, &VBO);
        glGenBuffers(1, &EBO);
        glBindVertexArray(VAO);
        glBindBuffer(GL_ARRAY_BUFFER, VBO);
        glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), &vertices[0], GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, EBO);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int), &indices[0], GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, Normal));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, TexCoords));
        glBindVertexArray(0);
    }
    void Draw() {
        glBindVertexArray(VAO);
        glDrawElements(GL_TRIANGLES, indices.size(), GL_UNSIGNED_INT, 0);
        glBindVertexArray(0);
    }
    void Cleanup() {
        glDeleteVertexArrays(1, &VAO);
        glDeleteBuffers(1, &VBO);
        glDeleteBuffers(1, &EBO);
    }
};

bool LoadModel(const std::string& path, std::vector<Mesh>& meshes) {
    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFile(path, aiProcess_Triangulate | aiProcess_FlipUVs | aiProcess_GenNormals);
    if(!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
        std::cerr << "ERROR::ASSIMP::" << importer.GetErrorString() << std::endl;
        return false;
    }
    std::function<void(aiNode*, const aiScene*)> processNode;
    processNode = [&](aiNode* node, const aiScene* scene) {
        for(unsigned int i = 0; i < node->mNumMeshes; i++) {
            aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
            Mesh resultMesh;
            for(unsigned int j = 0; j < mesh->mNumVertices; j++) {
                Vertex vertex;
                vertex.Position = glm::vec3(mesh->mVertices[j].x, mesh->mVertices[j].y, mesh->mVertices[j].z);
                if(mesh->HasNormals()) {
                    vertex.Normal = glm::vec3(mesh->mNormals[j].x, mesh->mNormals[j].y, mesh->mNormals[j].z);
                } else {
                    vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
                }
                if(mesh->mTextureCoords[0]) {
                    vertex.TexCoords = glm::vec2(mesh->mTextureCoords[0][j].x, mesh->mTextureCoords[0][j].y);
                } else {
                    vertex.TexCoords = glm::vec2(0.0f, 0.0f);
                }
                resultMesh.vertices.push_back(vertex);
            }
            for(unsigned int j = 0; j < mesh->mNumFaces; j++) {
                aiFace face = mesh->mFaces[j];
                for(unsigned int k = 0; k < face.mNumIndices; k++) {
                    resultMesh.indices.push_back(face.mIndices[k]);
                }
            }
            resultMesh.Setup();
            meshes.push_back(resultMesh);
        }
        for(unsigned int i = 0; i < node->mNumChildren; i++) {
            processNode(node->mChildren[i], scene);
        }
    };
    processNode(scene->mRootNode, scene);
    std::cout << "Loaded model with " << meshes.size() << " meshes" << std::endl;
    return true;
}

Mesh CreateSphere(float radius, int segments) {
    Mesh mesh;
    for(int y = 0; y <= segments; y++) {
        for(int x = 0; x <= segments; x++) {
            float xSegment = (float)x / (float)segments;
            float ySegment = (float)y / (float)segments;
            float xPos = std::cos(xSegment * 2.0f * 3.14159f) * std::sin(ySegment * 3.14159f);
            float yPos = std::cos(ySegment * 3.14159f);
            float zPos = std::sin(xSegment * 2.0f * 3.14159f) * std::sin(ySegment * 3.14159f);
            Vertex vertex;
            vertex.Position = glm::vec3(xPos, yPos, zPos) * radius;
            vertex.Normal = glm::normalize(glm::vec3(xPos, yPos, zPos));
            vertex.TexCoords = glm::vec2(xSegment, ySegment);
            mesh.vertices.push_back(vertex);
        }
    }
    for(int y = 0; y < segments; y++) {
        for(int x = 0; x < segments; x++) {
            mesh.indices.push_back(y * (segments + 1) + x);
            mesh.indices.push_back((y + 1) * (segments + 1) + x);
            mesh.indices.push_back((y + 1) * (segments + 1) + x + 1);
            mesh.indices.push_back(y * (segments + 1) + x);
            mesh.indices.push_back((y + 1) * (segments + 1) + x + 1);
            mesh.indices.push_back(y * (segments + 1) + x + 1);
        }
    }
    mesh.Setup();
    return mesh;
}

int main() {
    // Load emotion model
    cv::dnn::Net net = cv::dnn::readNetFromONNX("assets/emotion-ferplus-8.onnx");
    if(net.empty()) {
        std::cerr << "Failed to load ONNX model!\n";
        return -1;
    }
    net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
    
    // Load face cascade
    cv::CascadeClassifier faceCascade;
    std::vector<std::string> cascadePaths = {
        "assets/haarcascade_frontalface_default.xml",
        "../assets/haarcascade_frontalface_default.xml"
    };
    
    bool cascadeLoaded = false;
    for(const auto& path : cascadePaths) {
        if(faceCascade.load(path)) {
            std::cout << "✓ Face cascade loaded from: " << path << std::endl;
            cascadeLoaded = true;
            break;
        }
    }
    
    // Open webcam
    cv::VideoCapture cap(0);
    if(!cap.isOpened()) {
        std::cerr << "Cannot open camera\n";
        return -1;
    }
    
    int frameWidth = cap.get(cv::CAP_PROP_FRAME_WIDTH);
    int frameHeight = cap.get(cv::CAP_PROP_FRAME_HEIGHT);
    
    // Init GLFW
    if(!glfwInit()) {
        std::cerr << "GLFW init failed\n";
        return -1;
    }
    
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    
    GLFWwindow* window = glfwCreateWindow(800, 600, "Emotion 3D Avatar", NULL, NULL);
    if(!window) {
        std::cerr << "Window creation failed\n";
        glfwTerminate();
        return -1;
    }
    
    glfwMakeContextCurrent(window);
    
    if(!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        std::cerr << "GLAD init failed\n";
        return -1;
    }
    
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE); // Disable culling so model is visible from all angles
    
    GLuint shaderProgram = createShaderProgram();
    
    // Load 3D model
    std::vector<Mesh> faceMeshes;
    bool modelLoaded = false;
    
    std::vector<std::string> modelPaths = {
        "assets/face.glb",
        "assets/face.obj",
        "../assets/face.glb"
    };
    
    for(const auto& path : modelPaths) {
        if(LoadModel(path, faceMeshes)) {
            std::cout << "✓ Loaded model: " << path << std::endl;
            modelLoaded = true;
            break;
        }
    }
    
    if(!modelLoaded) {
        std::cout << "No 3D model found, using sphere\n";
        faceMeshes.push_back(CreateSphere(1.0f, 50));
    }
    
    // Calculate model bounds
    glm::vec3 minBounds(FLT_MAX), maxBounds(-FLT_MAX);
    for(auto& mesh : faceMeshes) {
        for(auto& vertex : mesh.vertices) {
            minBounds = glm::min(minBounds, vertex.Position);
            maxBounds = glm::max(maxBounds, vertex.Position);
        }
    }
    
    glm::vec3 modelCenter = (minBounds + maxBounds) * 0.5f;
    glm::vec3 modelSize = maxBounds - minBounds;
    float maxDimension = glm::max(glm::max(modelSize.x, modelSize.y), modelSize.z);
    float modelScale = 2.0f / maxDimension;
    
    // Initial state
    Color faceColor = {0.9f, 0.8f, 0.7f};
    int frameCount = 0;
    std::vector<float> lastProbs(8, 0.125f);
    std::vector<float> smoothedProbs(8, 0.125f);
    float SMOOTHING_FACTOR = 0.3f;
    
    HeadPose currentPose, targetPose;
    float referenceFaceSize = 0.0f;
    bool headTrackingEnabled = true;
    float modelBaseRotationX = 270.0f;
    float modelBaseRotationY = 0.0f;
    float modelBaseRotationZ = 0.0f;
    float modelVerticalOffset = 0.0f;
    
    std::cout << "\n=== CONTROLS ===\n";
    std::cout << "ESC - Exit\n";
    std::cout << "T - Toggle head tracking\n";
    std::cout << "X/Y/Z - Rotate model 90°\n";
    std::cout << "R - Reset\n";
    std::cout << "================\n\n";
    
    // Main loop
    while(!glfwWindowShouldClose(window)) {
        cv::Mat frame;
        cap >> frame;
        if(frame.empty()) break;
        
        // Emotion detection
        if(frameCount % 1 == 0) {
            cv::Mat gray;
            cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
            
            std::vector<cv::Rect> faces;
            cv::Mat faceROI = gray;
            
            if(!faceCascade.empty()) {
                cv::Mat equalizedGray;
                cv::equalizeHist(gray, equalizedGray);
                faceCascade.detectMultiScale(equalizedGray, faces, 1.05, 2, 0, cv::Size(30, 30), cv::Size());
                
                if(!faces.empty()) {
                    cv::Rect largestFace = faces[0];
                    for(const auto& face : faces) {
                        if(face.area() > largestFace.area()) largestFace = face;
                    }
                    faceROI = gray(largestFace);
                    cv::rectangle(frame, largestFace, cv::Scalar(0, 255, 0), 2);
                    
                    if(headTrackingEnabled) {
                        float faceCenterX = largestFace.x + largestFace.width / 2.0f;
                        float faceCenterY = largestFace.y + largestFace.height / 2.0f;
                        targetPose.x = -((faceCenterX / frameWidth) * 2.0f - 1.0f) * 1.5f;
                        targetPose.y = -((faceCenterY / frameHeight) * 2.0f - 1.0f) * 1.2f;
                        float faceSize = std::sqrt(largestFace.area());
                        if(referenceFaceSize == 0.0f) referenceFaceSize = faceSize;
                        targetPose.scale = (faceSize / referenceFaceSize) * 1.0f;
                        targetPose.scale = glm::clamp(targetPose.scale, 0.7f, 1.5f);
                        targetPose.yaw = targetPose.x * 25.0f;
                        targetPose.pitch = targetPose.y * -15.0f;
                    }
                }
            }
            
            cv::Mat processedFace;
            cv::resize(faceROI, processedFace, cv::Size(64, 64));
            processedFace.convertTo(processedFace, CV_32F);
            cv::Mat blob = cv::dnn::blobFromImage(processedFace, 1.0, cv::Size(64, 64), cv::Scalar(0), false, false);
            
            net.setInput(blob);
            cv::Mat out = net.forward();
            
            if(out.total() == 8) {
                std::vector<float> logits(out.ptr<float>(), out.ptr<float>() + out.total());
                std::vector<float> rawProbs = softmax(logits, 0.5f);
                float NEUTRAL_PENALTY = 0.7f;
                rawProbs[0] *= NEUTRAL_PENALTY;
                float sum = 0.0f;
                for(auto p : rawProbs) sum += p;
                for(auto& p : rawProbs) p /= sum;
                lastProbs = rawProbs;
                for(size_t i = 0; i < lastProbs.size(); i++) {
                    smoothedProbs[i] = SMOOTHING_FACTOR * lastProbs[i] + (1.0f - SMOOTHING_FACTOR) * smoothedProbs[i];
                }
            }
        }
        
        frameCount++;
        currentPose.smoothUpdate(targetPose, 0.25f);
        
        Color targetColor = getColorFromEmotion(smoothedProbs);
        faceColor = smoothColor(faceColor, targetColor, 0.1f);
        
        const char* emotionNames[] = {"Neutral", "Happy", "Surprise", "Sad", "Angry", "Disgust", "Fear", "Contempt"};
        int detectedIdx = std::max_element(smoothedProbs.begin(), smoothedProbs.end()) - smoothedProbs.begin();
        std::string emotionText = std::string(emotionNames[detectedIdx]) + ": " + std::to_string((int)(smoothedProbs[detectedIdx] * 100)) + "%";
        cv::putText(frame, emotionText, cv::Point(10, 30), cv::FONT_HERSHEY_SIMPLEX, 1.0, cv::Scalar(0, 255, 0), 2);
        
        // Render
        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        
        glUseProgram(shaderProgram);
        glm::mat4 model = glm::mat4(1.0f);
        model = glm::rotate(model, glm::radians(modelBaseRotationX), glm::vec3(1, 0, 0));
        model = glm::rotate(model, glm::radians(modelBaseRotationY), glm::vec3(0, 1, 0));
        model = glm::rotate(model, glm::radians(modelBaseRotationZ), glm::vec3(0, 0, 1));
        
        // Apply vertical offset
        model = glm::translate(model, glm::vec3(0.0f, modelVerticalOffset, 0.0f));
        
        // Center model
        model = glm::translate(model, -modelCenter);
        
        // Scale model
        model = glm::scale(model, glm::vec3(modelScale));
        
        // Head tracking
        if(headTrackingEnabled) {
            model = glm::translate(model, glm::vec3(currentPose.x, currentPose.y, 0.0f));
            model = glm::rotate(model, glm::radians(currentPose.yaw), glm::vec3(0, 1, 0));
            model = glm::rotate(model, glm::radians(currentPose.pitch), glm::vec3(1, 0, 0));
            model = glm::scale(model, glm::vec3(currentPose.scale));
        }
        
        glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 0.0f, 3.5f), glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 projection = glm::perspective(glm::radians(45.0f), 800.0f / 600.0f, 0.1f, 100.0f);
        
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniform3f(glGetUniformLocation(shaderProgram, "faceColor"), faceColor.r, faceColor.g, faceColor.b);
        glUniform3f(glGetUniformLocation(shaderProgram, "lightPos"), 10.0f, 10.0f, 10.0f);
        glUniform3f(glGetUniformLocation(shaderProgram, "viewPos"), 0.0f, 0.0f, 3.5f);
        glUniform3f(glGetUniformLocation(shaderProgram, "lightColor"), 1.0f, 1.0f, 1.0f);
        
        for(auto& mesh : faceMeshes) {
            mesh.Draw();
        }
        
        glfwSwapBuffers(window);
        glfwPollEvents();
        
        cv::imshow("Webcam", frame);
        
        int key = cv::waitKey(1);
        if(key == 27) break; // ESC
        if(key == 't' || key == 'T') {
            headTrackingEnabled = !headTrackingEnabled;
            std::cout << "Head Tracking: " << (headTrackingEnabled ? "ON" : "OFF") << "\n";
        }
        if(key == 'x' || key == 'X') {
            modelBaseRotationX += 90.0f;
            if(modelBaseRotationX >= 360.0f) modelBaseRotationX -= 360.0f;
            std::cout << "X Rotation: " << modelBaseRotationX << "°\n";
        }
        if(key == 'y' || key == 'Y') {
            modelBaseRotationY += 90.0f;
            if(modelBaseRotationY >= 360.0f) modelBaseRotationY -= 360.0f;
            std::cout << "Y Rotation: " << modelBaseRotationY << "°\n";
        }
        if(key == 'z' || key == 'Z') {
            modelBaseRotationZ += 90.0f;
            if(modelBaseRotationZ >= 360.0f) modelBaseRotationZ -= 360.0f;
            std::cout << "Z Rotation: " << modelBaseRotationZ << "°\n";
        }
        if(key == 'r' || key == 'R') {
            modelBaseRotationX = 270.0f;  // Reset to 270°
            modelBaseRotationY = 0.0f;
            modelBaseRotationZ = 0.0f;
            std::cout << "Reset to 270°\n";
        }
    }
    
    // Cleanup
    for(auto& mesh : faceMeshes) {
        mesh.Cleanup();
    }
    glDeleteProgram(shaderProgram);
    glfwDestroyWindow(window);
    glfwTerminate();
    
    return 0;
}