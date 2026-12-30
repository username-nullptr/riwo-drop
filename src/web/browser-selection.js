// File and transfer selections are keyed by identity so an incoming refresh
// cannot shift a check mark to another row. A range uses the full list order.
let lastSelection;
function selection() {
  return {
    active:false, anchor:null, chosen:new Set(),
    enter() { focusList(this); this.active = true; },
    clear() { this.active = false; this.anchor = null; this.chosen.clear(); },
    refresh(keys) {
      const live = new Set(keys);
      if (!live.size) this.clear();
      if (!live.has(this.anchor)) this.anchor = null;
      for (const key of this.chosen) if (!live.has(key)) this.chosen.delete(key);
    },
    all(keys) {
      this.enter();
      this.chosen = new Set(keys);
    },
    pick(event,key,keys,first = 0) {
      if (event.target?.closest?.('a,button,details')) return false;
      focusList(this);
      const ctrl = event.ctrlKey || event.metaKey;
      if (!this.active && !ctrl && !event.shiftKey) {
        this.anchor = key;
        return false;
      }
      this.enter();
      if (event.shiftKey) {
        if (!ctrl) this.chosen.clear();
        this.anchor ??= keys[first];
        const start = keys.indexOf(this.anchor), end = keys.indexOf(key);
        for (let i=Math.min(start,end); i<=Math.max(start,end); ++i) this.chosen.add(keys[i]);
      } else {
        this.anchor = key;
        if (this.chosen.has(key)) this.chosen.delete(key);
        else this.chosen.add(key);
      }
      return true;
    }
  };
}
const selections = [selection(),selection()];
const tasks = selection();
const uploadErrors = selection();
const errorRows = () => [...$('results').children];

for (const name of ['multiSelect','multiTasks','multiErrors']) {
  $(name).prepend(icon('M3 7V5Q3 3 5 3H7M17 3H19Q21 3 21 5V7M3 17V19Q3 21 5 21H7M11 3H13M3 11V13M21 10V11M10 21H11M12 12L21 15L17 17L15 21ZM17 17L21 21'));
}

// Paging and refreshing keep the selection. Moving to another list ends it.
function focusList(next) {
  if (lastSelection===next) return;
  const previous = lastSelection;
  lastSelection = next;
  if (!previous) return;
  const redraw = previous.active;
  previous.clear();
  if (!redraw) return;
  if (previous===tasks) updateTaskBar();
  else if (previous===uploadErrors) updateErrors();
  else if (previous===selections[tab]) render();
}
function selectTab(index) {
  tab = index;
  focusList(selections[tab]);
  $('downloadMenu').open = false;
  render();
}

function selectionRow(row,kind,active,marked,restoreFocus) {
  row.className = kind+(active ? ' selectable' : '')+(marked ? ' marked' : '');
  if (active) {
    row.setAttribute('role','checkbox');
    row.setAttribute('aria-checked',String(marked));
    row.tabIndex = 0;
    row.onkeydown = event => {
      if (event.key!==' ' || event.target!==row) return;
      event.preventDefault();
      row.onclick(event);
      restoreFocus?.();
    };
  } else {
    row.removeAttribute('role');
    row.removeAttribute('aria-checked');
    row.removeAttribute('tabindex');
    row.onkeydown = null;
  }
}
function updateErrors() {
  const rows = errorRows();
  uploadErrors.refresh(rows);
  const count = uploadErrors.chosen.size;
  $('errorBar').hidden = !rows.length;
  $('multiErrors').hidden = uploadErrors.active;
  $('selectErrors').hidden = $('endErrors').hidden = $('copyErrors').hidden =
    $('dismissErrors').hidden = !uploadErrors.active;
  $('copyErrors').disabled = $('dismissErrors').disabled = !count;
  $('selectErrors').textContent = count===rows.length ? '取消全选' : '全选';
  $('errorCount').textContent = uploadErrors.active ? '已选 '+count : (onDemand ? '分享失败 ' : '上传失败 ')+rows.length;
  for (const row of rows)
    selectionRow(row,'error',uploadErrors.active,uploadErrors.chosen.has(row));
}
function reportError(message) {
  const row = node('li',message,'error');
  row.onclick = event => { if (uploadErrors.pick(event,row,errorRows())) updateErrors(); };
  $('results').prepend(row);
  updateErrors();
}
$('multiErrors').onclick = () => { uploadErrors.enter(); updateErrors(); };
$('endErrors').onclick = () => { uploadErrors.clear(); updateErrors(); };
$('selectErrors').onclick = () => {
  const rows = errorRows();
  uploadErrors.all(uploadErrors.chosen.size===rows.length ? [] : rows);
  updateErrors();
};
$('copyErrors').onclick = () => copyContent($('copyErrors'),errorRows()
  .filter(row => uploadErrors.chosen.has(row)).map(row => row.textContent).join('\n'));
$('dismissErrors').onclick = () => {
  for (const row of uploadErrors.chosen) row.remove();
  uploadErrors.clear();
  updateErrors();
};
const groupFiles = () => files.filter(f => tab ? !f.mine : f.mine);
const groupKeys = () => groupFiles().map(downloadKey);
const chosenFiles = () => groupFiles().filter(f => !selections[tab].active || selections[tab].chosen.has(downloadKey(f)));
const pendingFiles = () => tab ? chosenFiles().filter(f => resumable(f) && canEnqueue(f)) : [];

function updateBatch() {
  const state = selections[tab], count = state.chosen.size;
  const total = groupFiles().length;
  $('batch').hidden = !total;
  $('multiSelect').hidden = state.active;
  $('selectAll').hidden = $('endSelection').hidden = !state.active;
  $('selectAll').textContent = count===total ? '取消全选' : '全选';
  $('unshareSelected').hidden = tab!==0 || !state.active;
  $('unshareSelected').disabled = !count;
  $('downloadGroup').hidden = !tab;
  $('downloadAll').disabled = !pendingFiles().length;
  $('downloadAll').textContent = state.active ? '下载' : '全部下载';
  $('downloadTo').textContent = state.active ? '下载至' : '全部下载至';
  $('downloadTo').disabled = $('downloadAll').disabled;
  $('downloadMenu').setAttribute('aria-disabled',String($('downloadAll').disabled));
  if ($('downloadAll').disabled) $('downloadMenu').open = false;
  const active = [...downloads.values()].filter(job => job.running).length;
  $('transferCount').textContent = state.active ? '已选 '+count :
    tab ? '传输中 '+active+' / '+maxTransfers : '共 '+total+' 项';
  updateTaskBar();
}

function updateTaskBar() {
  tasks.refresh(downloads.keys());
  const count = tasks.chosen.size;
  $('taskBar').hidden = !downloads.size;
  $('multiTasks').hidden = tasks.active;
  $('selectTasks').hidden = $('endTasks').hidden = $('pauseTasks').hidden =
    $('resumeTasks').hidden = $('cancelTasks').hidden = !tasks.active;
  $('selectTasks').textContent = count===downloads.size ? '取消全选' : '全选';
  $('taskCount').textContent = tasks.active ? '已选 '+count : '下载进度';
  let pause = false, resume = false, cancel = false, close = false;
  for (const [key,job] of downloads) {
    const marked = tasks.chosen.has(key);
    selectionRow(job.row,'row',tasks.active,marked);
    job.toggle.hidden = job.cancel.hidden = tasks.active;
    if (marked && !job.saving) {
      if (job.complete) close = true;
      else {
        cancel = true;
        if (job.paused) resume = true;
        else pause = true;
      }
    }
  }
  $('pauseTasks').disabled = !pause;
  $('resumeTasks').disabled = !resume;
  $('cancelTasks').disabled = !cancel && !close;
  $('cancelTasks').textContent = cancel ? (close ? '取消并关闭' : '取消下载') : '关闭';
}

$('multiTasks').onclick = () => { tasks.enter(); updateTaskBar(); };
$('endTasks').onclick = () => { tasks.clear(); updateTaskBar(); };
$('selectTasks').onclick = () => {
  tasks.all(tasks.chosen.size===downloads.size ? [] : downloads.keys());
  updateTaskBar();
};
function changeTasks(action) {
  for (const key of tasks.chosen) downloads.get(key)?.change(action);
  if (action==='cancel') tasks.clear();
  scheduleDownloads();
}
$('pauseTasks').onclick = () => changeTasks('pause');
$('resumeTasks').onclick = () => changeTasks('resume');
$('cancelTasks').onclick = () => changeTasks('cancel');

$('multiSelect').onclick = () => { selections[tab].enter(); render(); };
$('endSelection').onclick = () => { selections[tab].clear(); render(); };
$('selectAll').onclick = () => {
  const keys = groupKeys();
  selections[tab].all(selections[tab].chosen.size===keys.length ? [] : keys);
  render();
};
$('unshareSelected').onclick = async () => {
  if (tab || !selections[tab].active) return;
  const batch = chosenFiles();
  selections[tab].clear();
  render();
  for (const file of batch) await unshare(file,false);
  await refresh();
};
