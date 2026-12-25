// In Project Settings > Script properties, set SHEET_ID and SHEET_KEY.
// Only the DuLieu layout is used by this firmware. Keep the spreadsheet private.
const HEADERS = {
  DuLieu: ["Thời gian", "Thiết bị", "Nhịp tim (nhịp/phút)", "SpO2 (%)", "Nhiệt độ da (°C)", "GSR (mV)",
           "GSR thay đổi (%)", "HA tâm thu ước lượng", "HA tâm trương ước lượng", "SQI", "Cờ trạng thái", "Mã dòng"]
};

function doPost(e) {
  const props = PropertiesService.getScriptProperties();
  const secret = props.getProperty("SHEET_KEY");
  const id = props.getProperty("SHEET_ID");
  if (!id || !secret || secret.length < 32) return ContentService.createTextOutput("not configured");
  let req;
  try { req = JSON.parse(e.postData.contents); } catch (err) { return ContentService.createTextOutput("bad json"); }
  if (!req || req.key !== secret) return ContentService.createTextOutput("denied");
  const name = "DuLieu";
  const rows = req.rows;
  if (req.sheet !== name || !Array.isArray(rows) || rows.length < 1 || rows.length > 30 ||
      !rows.every(r => Array.isArray(r) && r.length === 12 &&
        typeof r[0] === "string" && /^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d|t\+\d+s)$/.test(r[0]) &&
        typeof r[1] === "string" && /^[A-Za-z0-9_][A-Za-z0-9_-]{0,31}$/.test(r[1]) &&
        r.slice(2,11).every(v => v === "" || Number.isFinite(v)) &&
        typeof r[11] === "string" && /^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$/.test(r[11]))) {
    return ContentService.createTextOutput("bad rows");
  }
  const lock = LockService.getScriptLock();
  lock.waitLock(10000);
  try {
    const ss = SpreadsheetApp.openById(id);
    let sh = ss.getSheetByName(name);
    if (!sh) { sh = ss.insertSheet(name); sh.appendRow(HEADERS[name]); sh.setFrozenRows(1); }
    const width = HEADERS[name].length;
    if (sh.getLastColumn() < width) sh.getRange(1, 1, 1, width).setValues([HEADERS[name]]);   // bang cu: them tieu de cot moi
    // Cot cuoi la ma dong (vd "1A2B3C4D-d57"). Khi vong gui lai mot lo vi mat phan hoi,
    // nhung dong da ghi trong 6 gio qua duoc bo qua, bang khong bi trung.
    const cache = CacheService.getScriptCache();
    const ids = rows.map(r => String((Array.isArray(r) && r[width - 1]) || ""));
    const seen = ids.some(x => x) ? cache.getAll(ids.filter(x => x)) : {};
    const data = [];
    rows.forEach((r, i) => {
      if (!Array.isArray(r) || (ids[i] && seen[ids[i]])) return;
      const x = r.slice(0, width); while (x.length < width) x.push(""); data.push(x);
    });
    if (data.length) {
      sh.getRange(sh.getLastRow() + 1, 1, data.length, width).setValues(data);
      const mark = {}; ids.forEach(x => { if (x) mark[x] = "1"; });
      cache.putAll(mark, 21600);
    }
  } finally {
    lock.releaseLock();
  }
  return ContentService.createTextOutput(String(rows.length));
}

// Run manually before deploying. This writes one labeled diagnostic row.
function testWrite() {
  const key = PropertiesService.getScriptProperties().getProperty("SHEET_KEY");
  const time = Utilities.formatDate(new Date(), "Asia/Ho_Chi_Minh", "yyyy-MM-dd HH:mm:ss");
  const row = [time,"TEST","","","","","","","","",0,Utilities.getUuid()];
  const contents = JSON.stringify({key:key, sheet:"DuLieu", rows:[row]});
  const result = doPost({postData:{contents:contents}}).getContent();
  if (result !== "1") throw new Error(result);
  console.log("OK: TEST");
}
