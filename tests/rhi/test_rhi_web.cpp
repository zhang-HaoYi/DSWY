#define WIN32_LEAN_AND_MEAN
#include <iostream>
#include <fstream>

#include "message/print.hpp"
#include "rhi/webui/core/webui_context.h"
#include "rhi/webui/bridge/command_bridge.h"

int main() {
    // 启用日志输出
    MES::set_log_enable(true);

    print(MES::_inf, "<test_rhi_web> RHI WebUI Backend Visual Test");
    
    // Create temp directory
    std::string temp_dir = "webui_test_temp";
    #ifdef _WIN32
    system(("mkdir " + temp_dir + " 2>nul").c_str());
    #else
    system(("mkdir -p " + temp_dir).c_str());
    #endif
    
    // Write HTML file with animated triangle
    std::ofstream html(temp_dir + "/index.html");
    html << R"html(<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>RHI WebUI Test</title>
<style>
body { background: #1a1a2e; color: #eee; font-family: Arial; text-align: center; padding: 20px; margin: 0; }
h1 { color: #e94560; margin-bottom: 10px; }
canvas { border: 2px solid #e94560; background: #0f0f23; display: block; margin: 0 auto; }
.panel { background: #16213e; padding: 15px; border-radius: 10px; margin: 10px; display: inline-block; }
button { background: #e94560; color: white; border: none; padding: 10px 20px; border-radius: 5px; cursor: pointer; margin: 5px; }
button:hover { background: #c73e54; }
#log { background: #0f3460; padding: 10px; border-radius: 5px; text-align: left; max-height: 150px; overflow-y: auto; margin-top: 15px; font-size: 12px; }
.info { color: #4ecca3; }
.warn { color: #f39c12; }
.status { margin-top: 10px; color: #888; font-size: 14px; }
</style>
</head>
<body>
<h1>RHI WebUI Backend Test</h1>
<canvas id="glCanvas" width="600" height="400"></canvas>
<div class="panel" style="margin-top: 15px;">
<button onclick="toggleAnimation()">Pause/Resume</button>
<button onclick="changeColor()">Random Color</button>
<button onclick="changeSpeed()">Change Speed</button>
</div>
<div class="status" id="status">FPS: 0 | Angle: 0</div>
<div id="log"><div class="info">Initializing WebGL...</div></div>
<script>
var canvas = document.getElementById('glCanvas');
var gl = canvas.getContext('webgl2') || canvas.getContext('webgl');
var logDiv = document.getElementById('log');
var statusDiv = document.getElementById('status');

var angle = 0;
var color = [1, 0.3, 0.2, 1];
var animating = true;
var speed = 0.02;
var lastTime = 0;
var frameCount = 0;
var fps = 0;

function log(m, c) {
    var d = document.createElement('div');
    d.className = c || 'info';
    d.textContent = '[' + new Date().toLocaleTimeString() + '] ' + m;
    logDiv.appendChild(d);
    logDiv.scrollTop = logDiv.scrollHeight;
    if (logDiv.children.length > 50) logDiv.removeChild(logDiv.firstChild);
}

// Vertex shader with rotation
var vsSource = '#version 300 es\n' +
    'in vec2 a_position;\n' +
    'uniform float u_angle;\n' +
    'void main() {\n' +
    '    float c = cos(u_angle);\n' +
    '    float s = sin(u_angle);\n' +
    '    mat2 rot = mat2(c, s, -s, c);\n' +
    '    gl_Position = vec4(rot * a_position, 0.0, 1.0);\n' +
    '}';

// Fragment shader with color
var fsSource = '#version 300 es\n' +
    'precision mediump float;\n' +
    'uniform vec4 u_color;\n' +
    'out vec4 fragColor;\n' +
    'void main() {\n' +
    '    fragColor = u_color;\n' +
    '}';

// Compile shaders
var vs = gl.createShader(gl.VERTEX_SHADER);
gl.shaderSource(vs, vsSource);
gl.compileShader(vs);
if (!gl.getShaderParameter(vs, gl.COMPILE_STATUS)) {
    log('Vertex shader error: ' + gl.getShaderInfoLog(vs), 'warn');
}

var fs = gl.createShader(gl.FRAGMENT_SHADER);
gl.shaderSource(fs, fsSource);
gl.compileShader(fs);
if (!gl.getShaderParameter(fs, gl.COMPILE_STATUS)) {
    log('Fragment shader error: ' + gl.getShaderInfoLog(fs), 'warn');
}

// Link program
var pg = gl.createProgram();
gl.attachShader(pg, vs);
gl.attachShader(pg, fs);
gl.linkProgram(pg);
if (!gl.getProgramParameter(pg, gl.LINK_STATUS)) {
    log('Program link error: ' + gl.getProgramInfoLog(pg), 'warn');
}
gl.useProgram(pg);

// Create buffer with triangle vertices
var buf = gl.createBuffer();
gl.bindBuffer(gl.ARRAY_BUFFER, buf);
gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
     0.0,  0.5,
    -0.5, -0.5,
     0.5, -0.5
]), gl.STATIC_DRAW);

var posLoc = gl.getAttribLocation(pg, 'a_position');
gl.enableVertexAttribArray(posLoc);
gl.vertexAttribPointer(posLoc, 2, gl.FLOAT, false, 0, 0);

var uColor = gl.getUniformLocation(pg, 'u_color');
var uAngle = gl.getUniformLocation(pg, 'u_angle');

log('WebGL initialized: ' + gl.getParameter(gl.VERSION));
log('Shader: ' + gl.getParameter(gl.SHADING_LANGUAGE_VERSION));

// Animation loop
function render(time) {
    if (!animating) {
        requestAnimationFrame(render);
        return;
    }

    // Calculate FPS
    frameCount++;
    if (time - lastTime >= 1000) {
        fps = frameCount;
        frameCount = 0;
        lastTime = time;
    }

    // Update angle
    angle += speed;
    if (angle > Math.PI * 2) angle -= Math.PI * 2;

    // Rainbow color cycle
    var r = Math.sin(angle * 2) * 0.5 + 0.5;
    var g = Math.sin(angle * 2 + 2.094) * 0.5 + 0.5;
    var b = Math.sin(angle * 2 + 4.189) * 0.5 + 0.5;
    color = [r, g, b, 1.0];

    // Clear and draw
    gl.clearColor(0.06, 0.06, 0.14, 1.0);
    gl.clear(gl.COLOR_BUFFER_BIT);

    gl.uniform4fv(uColor, color);
    gl.uniform1f(uAngle, angle);

    gl.drawArrays(gl.TRIANGLES, 0, 3);

    // Update status
    statusDiv.textContent = 'FPS: ' + fps + ' | Angle: ' + (angle * 180 / Math.PI).toFixed(1) + '° | Color: [' + color.map(function(v){return v.toFixed(2)}).join(', ') + ']';

    requestAnimationFrame(render);
}

function toggleAnimation() {
    animating = !animating;
    log(animating ? 'Animation resumed' : 'Animation paused');
}

function changeColor() {
    color = [Math.random(), Math.random(), Math.random(), 1.0];
    log('Color forced: [' + color.map(function(v){return v.toFixed(2)}).join(', ') + ']');
}

function changeSpeed() {
    speed = speed === 0.02 ? 0.05 : speed === 0.05 ? 0.1 : 0.02;
    log('Speed: ' + speed.toFixed(3));
}

// WebSocket connection
function connect() {
    try {
        var ws = new WebSocket('ws://' + location.hostname + ':8081');
        ws.onopen = function() { log('WebSocket connected'); };
        ws.onmessage = function(e) { log('CMD: ' + e.data); };
        ws.onclose = function() { setTimeout(connect, 3000); };
        ws.onerror = function() {};
    } catch(e) {}
}

// Start
requestAnimationFrame(render);
connect();
log('Animation started');
</script>
</body>
</html>)html";
    html.close();
    
    print(MES::_inf, "<test_rhi_web> HTML page: " + temp_dir + "/index.html");
    
    // Start servers
    rhi::webui::http_server http(8080);
    http.set_static_directory(temp_dir);
    
    rhi::webui::websocket_server ws(8081);
    ws.set_message_handler([](uint32_t id, const std::string& msg) {
        print(MES::_inf, "<test_rhi_web> Client " + std::to_string(id) + ": " + msg);
    });
    ws.set_connection_handler([](uint32_t id) {
        print(MES::_inf, "<test_rhi_web> Client " + std::to_string(id) + " connected");
    });
    
    http.start();
    ws.start();
    
    print(MES::_inf, "<test_rhi_web> ================================");
    print(MES::_inf, "<test_rhi_web> Open: http://localhost:8080");
    print(MES::_inf, "<test_rhi_web> Press Enter to stop...");
    print(MES::_inf, "<test_rhi_web> ================================");
    
    // Test command bridge
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    print(MES::_inf, "<test_rhi_web> Bridge test: " + cmd.dump());
    
    std::cin.get();
    
    ws.stop();
    http.stop();
    
    #ifdef _WIN32
    system(("rmdir /s /q " + temp_dir + " 2>nul").c_str());
    #else
    system(("rm -rf " + temp_dir).c_str());
    #endif
    
    print(MES::_inf, "<test_rhi_web> Done");
    return 0;
}
