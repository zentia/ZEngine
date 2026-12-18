// 美术资产生成提交页：纯 DOM + fetch，不依赖任何框架。
// 职责：收单（asset_id + 描述 + zone + 高度）→ POST 到本地 serve.py 队列接口 → 展示状态灯。

"use strict";

const $ = (id) => document.getElementById(id);

const ZONE_ANCHORS = {
  corner_nw: [-10.2, 0, -9.0],
  corner_ne: [10.2, 0, -9.0],
  corner_sw: [-10.2, 0, 9.0],
  corner_se: [10.2, 0, 9.0],
  edge_n: [0, 0, -9.7],
  edge_s: [0, 0, 9.7],
  edge_w: [-11.0, 0, 0],
  edge_e: [11.0, 0, 0],
};

const STATUS_LABEL = {
  queued: "排队中",
  designing: "生成设计图",
  generating: "图生 3D",
  importing: "接管进棋盘",
  asset_ready: "已完成",
  failed: "失败",
};

let selectedZone = null;

// ---- zone 选择 ----
document.querySelectorAll(".board-map .zone:not(.reserved)").forEach((el) => {
  el.addEventListener("click", () => {
    document.querySelectorAll(".board-map .zone").forEach((z) => z.classList.remove("selected"));
    el.classList.add("selected");
    selectedZone = el.dataset.zone;
    const a = ZONE_ANCHORS[selectedZone];
    $("zone-hint").textContent = "已选：" + selectedZone + "（锚点 " + JSON.stringify(a) + "）";
  });
});

// ---- 提交 ----
$("btn-submit").addEventListener("click", async () => {
  const assetId = $("asset-id").value.trim();
  const desc = $("asset-desc").value.trim();
  const height = parseFloat($("asset-height").value);

  if (!assetId) { flash("资产名不能为空"); return; }
  if (!desc) { flash("描述不能为空"); return; }
  if (!selectedZone) { flash("请点选一个位置"); return; }
  if (!(height > 0)) { flash("高度需大于 0"); return; }

  const body = {
    asset_id: assetId,
    label: assetId,
    description: desc,
    zone: selectedZone,
    anchor: ZONE_ANCHORS[selectedZone],
    height_m: height,
    created_at: new Date().toISOString(),
  };

  $("btn-submit").disabled = true;
  flash("提交中…");
  try {
    const resp = await fetch("/api/asset-requests", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
    const data = await resp.json();
    if (data.ok) {
      flash("已提交：" + assetId);
      $("asset-id").value = "";
      $("asset-desc").value = "";
      refreshQueue();
    } else {
      flash("提交失败：" + (data.error || "未知错误"));
    }
  } catch (err) {
    flash("提交失败：" + err.message + "（请确认 serve.py 已启动）");
  } finally {
    $("btn-submit").disabled = false;
  }
});

$("btn-refresh").addEventListener("click", refreshQueue);

function flash(msg) {
  $("status").textContent = msg;
}

// ---- 队列展示 ----
async function refreshQueue() {
  const box = $("queue");
  try {
    const resp = await fetch("/api/asset-requests");
    const data = await resp.json();
    const items = data.requests || [];
    if (!items.length) {
      box.innerHTML = '<div class="empty">队列为空。填写上面的表单提交第一个装饰物。</div>';
      return;
    }
    box.innerHTML = items.map(renderItem).join("");
  } catch (err) {
    box.innerHTML = '<div class="empty">无法读取队列：' + err.message + "（请确认 serve.py 已启动）</div>";
  }
}

function renderItem(r) {
  const st = r.status || "queued";
  const badge = STATUS_LABEL[st] || st;
  const log = (r.log || []).slice(-3).join("\n");
  const logHtml = log
    ? '<div class="log">' + escapeHtml(log) + "</div>"
    : "";
  const zone = r.zone || "（未指定）";
  const h = r.height_m != null ? r.height_m + "m" : "—";
  return (
    '<div class="req-item">' +
    '<span class="status-dot ' + st + '"></span>' +
    '<span class="name">' + escapeHtml(r.asset_id) + "</span>" +
    '<span class="desc">' + escapeHtml(r.description || "") + "</span>" +
    '<span class="badge ' + st + '">' + badge + "</span>" +
    '<span class="desc" style="flex:0 0 auto;min-width:120px">位置 ' + escapeHtml(zone) + " · 高 " + h + "</span>" +
    logHtml +
    "</div>"
  );
}

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, (c) => ({
    "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;",
  })[c]);
}

refreshQueue();
