#include "api_server.h"
#include "message/api/message_api.h"
#include "file/path.hpp"
#include <sstream>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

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
        if (sub.empty()) sub = "/";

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
        std::string sub = req.path.substr(13);
        LOG_INFO("收到下载请求: {}", sub);
        if (req.method == "GET" && storage_) {
            auto file = storage_->get_file_info_by_path(sub);
            if (file.has_value() && file->type == FileType::FILE) {
                auto content = storage_->download_file(file->id);
                if (content.has_value()) {
                    LOG_INFO("下载文件成功: {} ({} 字节)", sub, content->size());
                    auto resp = rhi::webui::http_response::ok("application/octet-stream");
                    resp.headers["Content-Disposition"] = "attachment; filename=\"" + file->name + "\"";
                    resp.body.assign(content->begin(), content->end());
                    return resp;
                }
            }
            LOG_ERROR("下载失败: {}", sub);
            return rhi::webui::http_response::not_found();
        }
    }

    if (req.path.rfind("/api/move", 0) == 0) {
        if (req.method == "POST") {
            try {
                auto j = json::parse(req.body);
                std::string source = j.value("source", "");
                std::string dest = j.value("dest", "");
                if (!source.empty() && !dest.empty()) {
                    return handle_api_move(source, dest);
                }
            } catch (...) {}
            return rhi::webui::http_response::internal_error();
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

    LOG_INFO("收到上传请求: {} ({} 字节)", path, body.size());

    auto file_id = storage_->upload_file(path, body);
    if (file_id > 0) {
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":true,"id":)" + std::to_string(file_id) + R"(,"size":)" + std::to_string(body.size()) + "}";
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
.toolbar button:disabled { opacity:0.5; cursor:not-allowed; }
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
.file-table .name { display:flex; align-items:center; gap:10px; cursor:pointer; }
.file-table .name:hover { color:#1a73e8; }
.file-table .icon { font-size:20px; }
.file-table .icon.dir { color:#fbbc04; }
.file-table .icon.file { color:#5f6368; }
.file-table .actions button { padding:4px 8px; font-size:12px; border:1px solid #dadce0; border-radius:4px; background:#fff; cursor:pointer; }
.file-table .actions button:hover { background:#fce8e6; color:#d93025; border-color:#d93025; }
.empty { text-align:center; padding:60px 20px; color:#5f6368; }
.status-bar { position:fixed; bottom:0; left:0; right:0; background:#fff; border-top:1px solid #e0e0e0; padding:8px 24px; font-size:12px; color:#5f6368; display:flex; justify-content:space-between; z-index:50; }
.modal-overlay { display:none; position:fixed; top:0; left:0; right:0; bottom:0; background:rgba(0,0,0,.5); z-index:100; align-items:center; justify-content:center; }
.modal-overlay.active { display:flex; }
.modal { background:#fff; border-radius:12px; padding:24px; width:400px; box-shadow:0 8px 32px rgba(0,0,0,.2); }
.modal h3 { margin-bottom:16px; }
.modal input { width:100%; padding:10px; border:1px solid #dadce0; border-radius:6px; font-size:14px; margin-bottom:16px; }
.modal .btn-group { display:flex; gap:8px; justify-content:flex-end; }
.modal button { padding:8px 16px; border-radius:6px; border:1px solid #dadce0; cursor:pointer; font-size:13px; }
.modal button.primary { background:#1a73e8; color:#fff; border-color:#1a73e8; }
.toast { position:fixed; top:20px; right:20px; padding:12px 20px; border-radius:8px; color:#fff; font-size:14px; z-index:200; animation:fadeIn .3s; }
.toast.success { background:#34a853; }
.toast.error { background:#d93025; }
@keyframes fadeIn { from{opacity:0;transform:translateY(-10px)} to{opacity:1;transform:translateY(0)} }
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
  <button onclick="loadFiles()">↻ 刷新</button>
</div>
<div class="content">
  <div class="sidebar">
    <div class="item active" onclick="navigate('/')"><span class="icon">📁</span>全部文件</div>
    <div class="item" onclick="filterByType('image')"><span class="icon">🖼️</span>图片</div>
    <div class="item" onclick="filterByType('video')"><span class="icon">🎬</span>视频</div>
    <div class="item" onclick="filterByType('doc')"><span class="icon">📄</span>文档</div>
    <div class="item" onclick="filterByType('music')"><span class="icon">🎵</span>音乐</div>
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
<div class="modal-overlay" id="moveModal">
  <div class="modal">
    <h3>移动文件</h3>
    <p id="moveSourceName" style="margin-bottom:12px;color:#5f6368;"></p>
    <input type="text" id="moveDestPath" placeholder="目标路径（如 /documents/）">
    <div class="btn-group">
      <button onclick="closeMoveModal()">取消</button>
      <button class="primary" onclick="moveFile()">移动</button>
    </div>
  </div>
</div>
<div class="toast" id="toast" style="display:none"></div>
<script>
var currentPath = '/';
var allFiles = [];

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
  navigate('/' + parts.join('/'));
}

function loadFiles() {
  document.getElementById('statusText').textContent = '加载中...';
  fetch('/api/files' + currentPath).then(function(r) {
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.json();
  }).then(function(files) {
    allFiles = files;
    renderFiles(files);
    document.getElementById('statusText').textContent = '就绪';
  }).catch(function(e) {
    document.getElementById('statusText').textContent = '加载失败: ' + e.message;
    showToast('加载失败: ' + e.message, 'error');
  });
}

function renderFiles(files) {
  var tbody = document.getElementById('fileList');
  var empty = document.getElementById('emptyMsg');
  tbody.innerHTML = '';
  if (files.length === 0) { empty.style.display='block'; return; }
  empty.style.display='none';
  files.sort(function(a,b) { return (b.type==='dir')-(a.type==='dir') || a.name.localeCompare(b.name); });
  files.forEach(function(f) {
    var tr = document.createElement('tr');
    var isDir = f.type === 'dir';
    var nameHtml = isDir
      ? '<div class="name" onclick="navigate(\'' + escapeJs(f.path) + '\')"><span class="icon dir">📁</span>' + escapeHtml(f.name) + '</div>'
      : '<div class="name"><span class="icon file">📄</span>' + escapeHtml(f.name) + '</div>';
    tr.innerHTML = '<td>' + nameHtml + '</td>'
      + '<td>' + (isDir ? '-' : formatSize(f.size)) + '</td>'
      + '<td>' + formatTime(f.modified) + '</td>'
      + '<td class="actions">'
      + '<button onclick="showMoveModal(\'' + escapeJs(f.path) + '\', \'' + escapeJs(f.name) + '\')">移动</button> '
      + (isDir ? '' : '<button onclick="download(\'' + escapeJs(f.path) + '\')">下载</button> ')
      + '<button onclick="del(\'' + escapeJs(f.path) + '\', \'' + escapeJs(f.name) + '\')">删除</button></td>';
    tbody.appendChild(tr);
  });
  document.getElementById('fileCount').textContent = files.length + ' 项';
}

function filterByType(type) {
  var exts = {
    image: ['jpg','jpeg','png','gif','bmp','webp','svg'],
    video: ['mp4','avi','mkv','mov','wmv','flv','webm'],
    doc: ['txt','doc','docx','pdf','xls','xlsx','ppt','pptx','md','json','xml','csv'],
    music: ['mp3','wav','flac','aac','ogg','wma','m4a']
  };
  var filtered = allFiles.filter(function(f) {
    if (f.type === 'dir') return true;
    var ext = f.name.split('.').pop().toLowerCase();
    return exts[type] && exts[type].indexOf(ext) >= 0;
  });
  renderFiles(filtered);
}

function formatSize(b) {
  if (b < 1024) return b + 'B';
  if (b < 1048576) return (b / 1024).toFixed(1) + 'KB';
  if (b < 1073741824) return (b / 1048576).toFixed(1) + 'MB';
  return (b / 1073741824).toFixed(2) + 'GB';
}

function formatTime(t) {
  if (!t) return '-';
  var d = new Date(t * 1000);
  return d.toLocaleDateString() + ' ' + d.toLocaleTimeString();
}

function escapeHtml(s) {
  return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
}

function escapeJs(s) {
  return s.replace(/\\/g,'\\\\').replace(/'/g,"\\'");
}

function download(path) {
  window.open('/api/download' + path);
}

function del(path, name) {
  if (!confirm('确定删除 ' + name + ' ?')) return;
  document.getElementById('statusText').textContent = '删除中...';
  fetch('/api/files' + path, {method: 'DELETE'}).then(function(r) {
    return r.json();
  }).then(function(data) {
    if (data.ok) {
      showToast('已删除: ' + name, 'success');
      loadFiles();
    } else {
      showToast('删除失败', 'error');
    }
  }).catch(function(e) {
    showToast('删除失败: ' + e.message, 'error');
  });
}

function uploadFiles(files) {
  if (!files || files.length === 0) return;
  document.getElementById('statusText').textContent = '上传中...';
  var pending = files.length;
  var done = 0;
  for (var i = 0; i < files.length; i++) {
    (function(f) {
      var reader = new FileReader();
      reader.onload = function(e) {
        var uploadPath = currentPath === '/' ? '/' + f.name : currentPath + '/' + f.name;
        fetch('/api/files' + uploadPath, {method: 'POST', body: e.target.result}).then(function(r) {
          return r.json();
        }).then(function(data) {
          done++;
          document.getElementById('statusText').textContent = '上传中... ' + done + '/' + pending;
          if (done === pending) {
            showToast('上传完成: ' + pending + ' 个文件', 'success');
            loadFiles();
          }
        }).catch(function(err) {
          done++;
          showToast('上传失败: ' + f.name, 'error');
          if (done === pending) loadFiles();
        });
      };
      reader.readAsArrayBuffer(f);
    })(files[i]);
  }
}

function showMkdirModal() {
  document.getElementById('mkdirModal').classList.add('active');
  var input = document.getElementById('folderName');
  input.value = '';
  input.focus();
}

function closeMkdirModal() {
  document.getElementById('mkdirModal').classList.remove('active');
}

function createFolder() {
  var name = document.getElementById('folderName').value.trim();
  if (!name) return;
  var newPath = currentPath === '/' ? '/' + name : currentPath + '/' + name;
  document.getElementById('statusText').textContent = '创建中...';
  fetch('/api/mkdir' + newPath, {method: 'POST'}).then(function(r) {
    return r.json();
  }).then(function(data) {
    if (data.ok) {
      showToast('文件夹已创建: ' + name, 'success');
      closeMkdirModal();
      loadFiles();
    } else {
      showToast('创建失败', 'error');
    }
  }).catch(function(e) {
    showToast('创建失败: ' + e.message, 'error');
  });
}

var moveSourcePath = '';

function showMoveModal(path, name) {
  moveSourcePath = path;
  document.getElementById('moveSourceName').textContent = '移动: ' + name;
  var defaultDest = currentPath === '/' ? '/' : currentPath + '/';
  document.getElementById('moveDestPath').value = defaultDest;
  document.getElementById('moveModal').classList.add('active');
  document.getElementById('moveDestPath').focus();
}

function closeMoveModal() {
  document.getElementById('moveModal').classList.remove('active');
}

function moveFile() {
  var dest = document.getElementById('moveDestPath').value.trim();
  if (!dest) return;
  if (!dest.startsWith('/')) dest = '/' + dest;
  var name = moveSourcePath.split('/').pop();
  if (!dest.endsWith('/')) dest = dest + '/';
  dest = dest + name;

  document.getElementById('statusText').textContent = '移动中...';
  fetch('/api/move', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({source: moveSourcePath, dest: dest})
  }).then(function(r) {
    return r.json();
  }).then(function(data) {
    if (data.ok) {
      showToast('已移动到: ' + dest, 'success');
      closeMoveModal();
      var destDir = dest.substring(0, dest.lastIndexOf('/')) || '/';
      if (destDir !== currentPath) {
        navigate(destDir);
      } else {
        loadFiles();
      }
    } else {
      showToast('移动失败，目标文件夹不存在', 'error');
    }
  }).catch(function(e) {
    showToast('移动失败: ' + e.message, 'error');
  });
}

function showToast(msg, type) {
  var toast = document.getElementById('toast');
  toast.textContent = msg;
  toast.className = 'toast ' + (type || 'success');
  toast.style.display = 'block';
  setTimeout(function() { toast.style.display = 'none'; }, 3000);
}

document.getElementById('folderName').addEventListener('keydown', function(e) {
  if (e.key === 'Enter') createFolder();
  if (e.key === 'Escape') closeMkdirModal();
});

document.getElementById('moveDestPath').addEventListener('keydown', function(e) {
  if (e.key === 'Enter') moveFile();
  if (e.key === 'Escape') closeMoveModal();
});

loadFiles();
</script>
</body>
</html>)html";

    auto resp = rhi::webui::http_response::ok("text/html; charset=utf-8");
    resp.body.assign(html.begin(), html.end());
    return resp;
}

rhi::webui::http_response ApiServer::handle_api_move(const std::string& source, const std::string& dest) {
    if (!storage_) return rhi::webui::http_response::internal_error();

    LOG_INFO("移动文件: {} -> {}", source, dest);

    auto source_file = storage_->get_file_info_by_path(source);
    if (!source_file.has_value()) {
        LOG_ERROR("源文件不存在: {}", source);
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":false,"error":"源文件不存在"})";
        resp.body.assign(json.begin(), json.end());
        return resp;
    }

    if (storage_->move_file(source_file->id, dest)) {
        auto resp = rhi::webui::http_response::ok("application/json");
        std::string json = R"({"ok":true})";
        resp.body.assign(json.begin(), json.end());
        return resp;
    }

    auto resp = rhi::webui::http_response::ok("application/json");
    std::string json = R"({"ok":false,"error":"目标文件夹不存在"})";
    resp.body.assign(json.begin(), json.end());
    return resp;
}

std::string ApiServer::get_upload_path(const rhi::webui::http_request& req) {
    return req.path;
}

} // namespace mycloud