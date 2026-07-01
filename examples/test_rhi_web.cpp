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
    
    // Write HTML file
    std::ofstream html(temp_dir + "/index.html");
    html << "<!DOCTYPE html>\n";
    html << "<html>\n<head>\n";
    html << "<meta charset=\"UTF-8\">\n";
    html << "<title>RHI WebUI Test</title>\n";
    html << "<style>\n";
    html << "body { background: #1a1a2e; color: #eee; font-family: Arial; text-align: center; padding: 20px; }\n";
    html << "h1 { color: #e94560; }\n";
    html << "canvas { border: 2px solid #e94560; background: #0f0f23; }\n";
    html << ".panel { background: #16213e; padding: 20px; border-radius: 10px; margin: 10px; display: inline-block; }\n";
    html << "button { background: #e94560; color: white; border: none; padding: 10px 20px; border-radius: 5px; cursor: pointer; margin: 5px; }\n";
    html << "button:hover { background: #c73e54; }\n";
    html << "#log { background: #0f3460; padding: 10px; border-radius: 5px; text-align: left; max-height: 200px; overflow-y: auto; margin-top: 20px; }\n";
    html << ".info { color: #4ecca3; }\n";
    html << ".warn { color: #f39c12; }\n";
    html << "</style>\n";
    html << "</head>\n<body>\n";
    html << "<h1>RHI WebUI Backend Test</h1>\n";
    html << "<div class=\"panel\">\n";
    html << "<h3>WebGL Triangle</h3>\n";
    html << "<canvas id=\"glCanvas\" width=\"400\" height=\"300\"></canvas><br>\n";
    html << "<button onclick=\"drawTriangle()\">Draw</button>\n";
    html << "<button onclick=\"clearCanvas()\">Clear</button>\n";
    html << "<button onclick=\"changeColor()\">Random Color</button>\n";
    html << "</div>\n";
    html << "<div class=\"panel\">\n";
    html << "<h3>WebSocket</h3>\n";
    html << "<div id=\"wsStatus\" class=\"info\">Connecting...</div>\n";
    html << "</div>\n";
    html << "<div id=\"log\"><div class=\"info\">Waiting...</div></div>\n";
    html << "<script>\n";
    html << "var canvas = document.getElementById('glCanvas');\n";
    html << "var gl = canvas.getContext('webgl2') || canvas.getContext('webgl');\n";
    html << "var ws, color = [1,0,0,1];\n";
    html << "function log(m,c){var d=document.createElement('div');d.className=c||'info';d.textContent=m;document.getElementById('log').appendChild(d);}\n";
    html << "function connect(){ws=new WebSocket('ws://'+location.hostname+':8081');ws.onopen=function(){log('WS connected');};ws.onmessage=function(e){log('CMD: '+e.data);};ws.onclose=function(){setTimeout(connect,3000);};}\n";
    html << "var vs=gl.createShader(gl.VERTEX_SHADER);gl.shaderSource(vs,'#version 300 es\\nin vec2 a;void main(){gl_Position=vec4(a,0,1);}');gl.compileShader(vs);\n";
    html << "var fs=gl.createShader(gl.FRAGMENT_SHADER);gl.shaderSource(fs,'#version 300 es\\nprecision mediump float;uniform vec4 c;out vec4 o;void main(){o=c;}');gl.compileShader(fs);\n";
    html << "var pg=gl.createProgram();gl.attachShader(pg,vs);gl.attachShader(pg,fs);gl.linkProgram(pg);gl.useProgram(pg);\n";
    html << "var buf=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,buf);\n";
    html << "var loc=gl.getAttribLocation(pg,'a');gl.enableVertexAttribArray(loc);gl.vertexAttribPointer(loc,2,gl.FLOAT,false,0,0);\n";
    html << "var ucolor=gl.getUniformLocation(pg,'c');\n";
    html << "function drawTriangle(){gl.bindBuffer(gl.ARRAY_BUFFER,buf);gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([0,.5,-.5,-.5,.5,-.5]),gl.STATIC_DRAW);gl.uniform4fv(ucolor,color);gl.clearColor(.06,.06,.14,1);gl.clear(gl.COLOR_BUFFER_BIT);gl.drawArrays(gl.TRIANGLES,0,3);log('Triangle drawn');}\n";
    html << "function clearCanvas(){gl.clearColor(.06,.06,.14,1);gl.clear(gl.COLOR_BUFFER_BIT);log('Cleared');}\n";
    html << "function changeColor(){color=[Math.random(),Math.random(),Math.random(),1];drawTriangle();}\n";
    html << "connect(); drawTriangle();\n";
    html << "</script>\n</body>\n</html>\n";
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
