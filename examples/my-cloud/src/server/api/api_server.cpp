#include "api_server.h"
#include "message/api/message_api.h"
#include "file/path.hpp"
#include <sstream>
#include <fstream>

namespace mycloud {

ApiServer::ApiServer() = default;

ApiServer::~ApiServer() {
    stop();
}

bool ApiServer::initialize(StorageManager* storage, uint16_t port) {
    storage_ = storage;
    port_ = port;

    http_server_ = std::make_unique<rhi::webui::http_server>(port);
    http_server_->set_request_handler([this](const rhi::webui::http_request& req) {
        return handle_request(req);
    });

    return true;
}

void ApiServer::start() {
    if (running_) return;

    if (http_server_->start()) {
        running_ = true;
        LOG_INFO("my-cloud-server 启动在端口 {}", port_);
        LOG_INFO("访问 http://localhost:{} 使用WebUI", port_);
    } else {
        LOG_ERROR("HTTP服务器启动失败");
    }
}

void ApiServer::stop() {
    if (running_ && http_server_) {
        http_server_->stop();
        running_ = false;
        LOG_INFO("HTTP服务器已停止");
    }
}

bool ApiServer::is_running() const {
    return running_;
}

uint16_t ApiServer::get_port() const {
    return port_;
}

rhi::webui::http_response ApiServer::handle_request(const rhi::webui::http_request& req) {
    LOG_INFO("{} {}", req.method, req.path);

    if (req.path == "/" || req.path == "/index.html") {
        return handle_webui();
    }

    if (req.path.rfind("/api/files", 0) == 0) {
        std::string sub = req.path.substr(10);
        if (sub.empty() || sub == "/") sub = "/";

        if (req.method == "GET") {
            return handle_api_list(sub);
        } else if (req.method == "POST") {
            return handle_api_upload(sub, req.body);
        } else if (req.method == "DELETE") {
            return handle_api_delete(sub);
        }
    }

    if (req.path.rfind("/api/mkdir", 0) == 0) {
        std::string sub = req.path.substr(10);
        if (req.method == "POST") {
            return handle_api_mkdir(sub);
        }
    }

    if (req.path.rfind("/api/download", 0) == 0) {
        std::string sub = req.path.substr(12);
        if (req.method == "GET" && storage_) {
            auto file = storage_->get_file_info_by_path(sub);
            if (file.has_value() && file->type == FileType::FILE) {
                auto content = storage_->download_file(file->id);
                if (content.has_value()) {
                    auto resp = rhi::webui::http_response::ok("application/octet-stream");
                    resp.body.assign(content->begin(), content->end());
                    return resp;
                }
            }
            return rhi::webui::http_response::not_found();
        }
    }

    return rhi::webui::http_response::not_found();
}

rhi::webui::http_response ApiServer::handle_api_list(const std::string& path) {
    if (!storage_) return rhi::webui::http_response::internal_error();

    auto files = storage_->list_directory(path);
    std::ostringstream json;
    json << "[";
    bool first = true;
    for (const auto& f : files) {
        if (!first) json << ",";
        json << R"({"id":)" << f.id
             << R"(,"name":")" << f.name << R"(")"
             << R"(,"path":")" << f.path << R"(")"
             << R"(,"size":)" << f.size
             << R"(,"type":")" << (f.type == FileType::DIRECTORY ? "dir" : "file") << R"(")"
             << R"(,"modified":)" << f.modified_time
             << "}";
        first = false;
    }
    json << "]";

    auto resp = rhi::webui::http_response::ok("application/json");
    std::string body = json.str();
    resp.body.assign(body.begin(), body.end());
    return resp;
}

rhi::webui::http_response ApiServer::handle_api_upload(const std::string& path, const std::string& body) {
    if (!storage_) return rhi::webui::http_response::internal_error();

    std::string full_path = path;
    if (full_path == "/") full_path = "/";

    auto file_id = storage_->upload_file(full_path, body);
    if (file_id > 0) {
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":true,"id":)" + std::to_string(file_id) + "}";
        resp.body.assign(json.begin(), json.end());
        return resp;
    }
    return rhi::webui::http_response::internal_error();
}

rhi::webui::http_response ApiServer::handle_api_delete(const std::string& path) {
    if (!storage_) return rhi::webui::http_response::internal_error();

    auto file = storage_->get_file_info_by_path(path);
    if (file.has_value()) {
        storage_->delete_file(file->id);
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":true})";
        resp.body.assign(json.begin(), json.end());
        return resp;
    }
    return rhi::webui::http_response::not_found();
}

rhi::webui::http_response ApiServer::handle_api_mkdir(const std::string& path) {
    if (!storage_) return rhi::webui::http_response::internal_error();

    if (storage_->create_directory(path)) {
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":true})";
        resp.body.assign(json.begin(), json.end());
        return resp;
    }
    return rhi::webui::http_response::internal_error();
}

rhi::webui::http_response ApiServer::handle_webui() {
    static const std::string html = R"html(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>my-cloud 私有云</title>
<style>
* { margin:0; padding:0; box-sizing:border-box; }
body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; background:#f5f7fa; color:#333; }
.header { background:linear-gradient(135deg,#1a73e8,#4285f4); color:#fff; padding:16px 24px; display:flex; align-items:center; gap:16px; box-shadow:0 2px 8px rgba(0,0,0,.15); }
.header h1 { font-size:20px; font-weight:600; }
.header .path { background:rgba(255,255,255,.2); padding:6px 14px; border-radius:6px; font-size:14px; flex:1; }
.toolbar { padding:12px 24px; background:#fff; border-bottom:1px solid #e0e0e0; display:flex; gap:8px; }
.toolbar button { padding:8px 16px; border:1px solid #dadce0; border-radius:6px; background:#fff; cursor:pointer; font-size:13px; transition:all .2s; }
.toolbar button:hover { background:#e8f0fe; border-color:#1a73e8; color:#1a73e8; }
.toolbar button.primary { background:#1a73e8; color:#fff; border-color:#1a73e8; }
.toolbar button.primary:hover { background:#1557b0; }
.content { display:flex; height:calc(100vh - 110px); }
.sidebar { width:200px; background:#fff; border-right:1px solid #e0e0e0; padding:12px 0; }
.sidebar .item { padding:10px 20px; cursor:pointer; font-size:14px; display:flex; align-items:center; gap:10px; }
.sidebar .item:hover { background:#e8f0fe; }
.sidebar .item.active { background:#e8f0fe; color:#1a73e8; font-weight:600; }
.sidebar .item .icon { font-size:18px; width:24px; text-align:center; }
.file-list { flex:1; overflow-y:auto; padding:16px 24px; }
.file-table { width:100%; border-collapse:collapse; }
.file-table th { text-align:left; padding:10px 12px; font-size:12px; color:#5f6368; border-bottom:1px solid #e0e0e0; font-weight:500; }
.file-table td { padding:10px 12px; border-bottom:1px solid #f0f0f0; font-size:14px; }
.file-table tr:hover { background:#f8f9fa; }
.file-table .name { display:flex; align-items:center; gap:10px; }
.file-table .icon { font-size:20px; }
.file-table .icon.dir { color:#fbbc04; }
.file-table .icon.file { color:#5f6368; }
.file-table .actions button { padding:4px 8px; font-size:12px; border:1px solid #dadce0; border-radius:4px; background:#fff; cursor:pointer; }
.file-table .actions button:hover { background:#fce8e6; color:#d93025; border-color:#d93025; }
.empty { text-align:center; padding:60px 20px; color:#5f6368; }
.status-bar { position:fixed; bottom:0; left:0; right:0; background:#fff; border-top:1px solid #e0e0e0; padding:8px 24px; font-size:12px; color:#5f6368; display:flex; justify-content:space-between; }
.modal-overlay { display:none; position:fixed; top:0; left:0; right:0; bottom:0; background:rgba(0,0,0,.5); z-index:100; align-items:center; justify-content:center; }
.modal-overlay.active { display:flex; }
.modal { background:#fff; border-radius:12px; padding:24px; width:400px; box-shadow:0 8px 32px rgba(0,0,0,.2); }
.modal h3 { margin-bottom:16px; }
.modal input { width:100%; padding:10px; border:1px solid #dadce0; border-radius:6px; font-size:14px; margin-bottom:16px; }
.modal .btn-group { display:flex; gap:8px; justify-content:flex-end; }
.modal button { padding:8px 16px; border-radius:6px; border:1px solid #dadce0; cursor:pointer; font-size:13px; }
.modal button.primary { background:#1a73e8; color:#fff; border-color:#1a73e8; }
</style>
</head>
<body>
<div class="header">
  <h1>my-cloud</h1>
  <div class="path" id="currentPath">/</div>
</div>
<div class="toolbar">
  <button onclick="goBack()" id="btnBack" disabled>← 返回</button>
  <button onclick="showMkdirModal()">+ 新建文件夹</button>
  <button class="primary" onclick="document.getElementById('fileInput').click()">↑ 上传文件</button>
  <input type="file" id="fileInput" multiple style="display:none" onchange="uploadFiles(this.files)">
  <button onclick="refresh()">↻ 刷新</button>
</div>
<div class="content">
  <div class="sidebar">
    <div class="item active" onclick="navigate('/')"><span class="icon">📁</span>全部文件</div>
    <div class="item" onclick="navigate('/')"><span class="icon">🖼️</span>图片</div>
    <div class="item" onclick="navigate('/')"><span class="icon">🎬</span>视频</div>
    <div class="item" onclick="navigate('/')"><span class="icon">📄</span>文档</div>
    <div class="item" onclick="navigate('/')"><span class="icon">🎵</span>音乐</div>
  </div>
  <div class="file-list">
    <table class="file-table">
      <thead><tr><th>名称</th><th>大小</th><th>修改时间</th><th>操作</th></tr></thead>
      <tbody id="fileList"></tbody>
    </table>
    <div class="empty" id="emptyMsg" style="display:none">此文件夹为空</div>
  </div>
</div>
<div class="status-bar">
  <span id="statusText">就绪</span>
  <span id="fileCount"></span>
</div>
<div class="modal-overlay" id="mkdirModal">
  <div class="modal">
    <h3>新建文件夹</h3>
    <input type="text" id="folderName" placeholder="文件夹名称" autofocus>
    <div class="btn-group">
      <button onclick="closeMkdirModal()">取消</button>
      <button class="primary" onclick="createFolder()">创建</button>
    </div>
  </div>
</div>
<script>
var currentPath = '/';
function navigate(path) {
  currentPath = path;
  document.getElementById('currentPath').textContent = path;
  document.getElementById('btnBack').disabled = (path === '/');
  loadFiles();
}
function goBack() {
  if (currentPath === '/') return;
  var parts = currentPath.split('/').filter(Boolean);
  parts.pop();
  navigate('/' + parts.join('/') || '/');
}
function loadFiles() {
  fetch('/api/files' + encodeURIComponent(currentPath)).then(r=>r.json()).then(files => {
    var tbody = document.getElementById('fileList');
    var empty = document.getElementById('emptyMsg');
    tbody.innerHTML = '';
    if (files.length === 0) { empty.style.display='block'; return; }
    empty.style.display='none';
    files.sort((a,b) => (b.type==='dir')-(a.type==='dir') || a.name.localeCompare(b.name));
    files.forEach(f => {
      var tr = document.createElement('tr');
      var isDir = f.type === 'dir';
      tr.innerHTML = '<td><div class="name"><span class="icon '+(isDir?'dir':'file')+'">'+(isDir?'📁':'📄')+'</span>'
        +'<a href="#" onclick="navigate(\''+f.path+'\');return false">'+f.name+'</a></div></td>'
        +'<td>'+(isDir?'-':formatSize(f.size))+'</td>'
        +'<td>'+formatTime(f.modified)+'</td>'
        +'<td class="actions">'+(isDir?'':'<button onclick="download(\''+f.path+'\')">下载</button> ')
        +'<button onclick="del(\''+f.path+'\')">删除</button></td>';
      tbody.appendChild(tr);
    });
    document.getElementById('fileCount').textContent = files.length + ' 项';
    document.getElementById('statusText').textContent = '就绪';
  }).catch(e => {
    document.getElementById('statusText').textContent = '加载失败: ' + e;
  });
}
function formatSize(b) { if(b<1024)return b+'B'; if(b<1048576)return (b/1024).toFixed(1)+'KB'; if(b<1073741824)return (b/1048576).toFixed(1)+'MB'; return (b/1073741824).toFixed(2)+'GB'; }
function formatTime(t) { if(!t)return '-'; var d=new Date(t*1000); return d.toLocaleDateString()+' '+d.toLocaleTimeString(); }
function download(path) { window.open('/api/download'+path); }
function del(path) {
  if (!confirm('确定删除 '+path.split('/').pop()+' ?')) return;
  fetch('/api/files'+path, {method:'DELETE'}).then(()=>loadFiles());
}
function uploadFiles(files) {
  for (var i=0;i<files.length;i++) {
    var f=files[i];
    var reader=new FileReader();
    reader.onload=function(e) {
      fetch('/api/files'+currentPath+'/'+f.name, {method:'POST',body:e.target.result}).then(()=>loadFiles());
    };
    reader.readAsText(f);
  }
}
function refresh() { loadFiles(); }
function showMkdirModal() { document.getElementById('mkdirModal').classList.add('active'); document.getElementById('folderName').focus(); }
function closeMkdirModal() { document.getElementById('mkdirModal').classList.remove('active'); }
function createFolder() {
  var name=document.getElementById('folderName').value.trim();
  if(!name)return;
  fetch('/api/mkdir'+currentPath+'/'+name, {method:'POST'}).then(()=>{closeMkdirModal();document.getElementById('folderName').value='';loadFiles();});
}
document.getElementById('folderName').addEventListener('keydown',function(e){if(e.key==='Enter')createFolder();if(e.key==='Escape')closeMkdirModal();});
loadFiles();
</script>
</body>
</html>)html";

    auto resp = rhi::webui::http_response::ok("text/html; charset=utf-8");
    resp.body.assign(html.begin(), html.end());
    return resp;
}

std::string ApiServer::get_upload_path(const rhi::webui::http_request& req) {
    return req.path;
}

} // namespace mycloud