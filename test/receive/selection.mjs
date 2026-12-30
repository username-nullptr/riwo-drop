import assert from 'node:assert/strict';
import { test } from 'node:test';
import { webcrypto } from 'node:crypto';
import { File } from 'node:buffer';
import { setTimeout as delay } from 'node:timers/promises';
import { file, receiver, settle } from './fixture.mjs';

test('file selections span pages and refreshes but reset when switching lists',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:54},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  const local = {...entries[0],mine:true,id:'local'};
  page.updateFiles([...entries,local]);
  const e = page.elements;
  const pick = (i,keys = {}) => e.files.children[i].onclick(keys);
  pick(1,{ctrlKey:true});
  assert.equal(e.transferCount.textContent,'已选 1');
  assert.equal(e.files.children[1].attributes['aria-checked'],'true');
  pick(3,{shiftKey:true});
  assert.equal(e.transferCount.textContent,'已选 3');
  pick(0,{ctrlKey:true});
  e.pager.children[3].onclick();
  pick(1,{ctrlKey:true,shiftKey:true});
  assert.equal(e.transferCount.textContent,'已选 52');
  e.selectAll.onclick();
  assert.equal(e.transferCount.textContent,'已选 54');
  e.selectAll.onclick();
  assert.equal(e.downloadAll.disabled,true);
  e.endSelection.onclick();
  e.multiSelect.onclick();
  pick(2);
  pick(3);
  page.updateFiles([...entries.slice(0,53).reverse(),local]);
  assert.equal(e.transferCount.textContent,'已选 1');
  e.pager.children[1].onclick();
  assert.equal(e.files.children[0].attributes['aria-checked'],'true');
  e.pager.children[3].onclick();
  e.tabs.children[0].onclick();
  assert.equal(e.multiSelect.hidden,false);
  assert.equal(e.downloadGroup.hidden,true);
  e.multiSelect.onclick();
  e.selectAll.onclick();
  const removed = [];
  page.fetch = async (url,init) => {
    if (init.method==='POST') removed.push(url);
    return {ok:true,json:async()=>({files:entries.slice(0,53)})};
  };
  await e.unshareSelected.onclick();
  assert.deepEqual(removed,['/s/key/remove/local']);
  e.tabs.children[1].onclick();
  assert.equal(e.multiSelect.hidden,false);
  assert.equal(e.selectAll.hidden,true);
  e.multiSelect.onclick();
  assert.equal(e.transferCount.textContent,'已选 0');
  pick(2);
  assert.equal(e.transferCount.textContent,'已选 1');
  const started = [];
  page.fetch = async url => { started.push(url); return new Promise(()=>{}); };
  e.downloadAll.onclick();
  await settle();
  assert.deepEqual(started,['/s/key/get/52?v='+entries[52].sha256]);
  assert.equal(e.downloadTo.textContent,'全部下载至');
});

test('task multiselect pauses, resumes and cancels a range without stopping unrelated jobs',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:4},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  page.updateFiles(entries);
  const active = new Set();
  page.fetch = async (url,{signal}) => {
    const id = url.split('?')[0].split('/').at(-1);
    active.add(id);
    return new Promise((_,reject) => signal.addEventListener('abort',() => { active.delete(id); reject(Error()); }));
  };
  const e = page.elements;
  e.downloadAll.onclick();
  await settle();
  const jobs = e.transfers.children;
  e.multiSelect.onclick();
  e.selectAll.onclick();
  jobs[1].onclick({ctrlKey:true});
  assert.equal(e.multiSelect.hidden,false);
  e.multiSelect.onclick();
  assert.equal(e.multiTasks.hidden,false);
  assert.equal(e.transferCount.textContent,'已选 0');
  jobs[1].onclick({ctrlKey:true});
  jobs[3].onclick({shiftKey:true});
  assert.equal(e.taskCount.textContent,'已选 3');
  assert.equal(jobs[1].attributes['aria-checked'],'true');
  assert.equal(jobs[0].attributes['aria-checked'],'false');
  const space = {target:jobs[0],key:' ',preventDefault() {}};
  jobs[0].onkeydown(space);
  assert.equal(jobs[0].attributes['aria-checked'],'true');
  jobs[0].onkeydown(space);
  e.pauseTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0']);
  e.resumeTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0','1','2']);
  e.cancelTasks.onclick();
  await settle();
  assert.deepEqual([...active],['0']);
  assert.deepEqual(jobs.map(j=>!!j.removed),[false,true,true,true]);
  e.multiTasks.onclick();
  e.selectTasks.onclick();
  assert.equal(e.taskCount.textContent,'已选 1');
  e.cancelTasks.onclick();
  await settle();
  assert.equal(e.taskBar.hidden,true);
});

test('download to a folder handles cancellation, unavailable APIs, and duplicate names',async () => {
  // WebCrypto completes on a worker. A fixed count of setImmediate turns
  // can elapse before that worker gets any CPU time on a busy test host.
  async function waitFor(done,description) {
    const deadline = performance.now()+2000;
    while (!done()) {
      if (performance.now()>=deadline) assert.fail(description);
      await delay(5);
    }
  }
  const page = receiver(1);
  await settle();
  const bytes = Buffer.from('copy');
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const entries = ['a','b','c'].map(id=>({...file,id,name:'photo.txt',sha256}));
  page.updateFiles(entries);
  const e = page.elements;
  await e.downloadTo.onclick();
  assert.match(e.notice.textContent,/不支持选择文件夹/);
  page.showDirectoryPicker = async () => { throw Object.assign(Error(),{name:'AbortError'}); };
  await e.downloadTo.onclick();
  assert.equal(e.transfers.children.length,0);
  e.multiSelect.onclick();
  e.files.children[1].onclick({});
  e.files.children[2].onclick({});
  assert.equal(e.downloadTo.textContent,'下载至');
  const saved = new Map([['photo.txt','original']]);
  page.showDirectoryPicker = async options => {
    assert.equal(options.mode,'readwrite');
    return {name:'target',async getFileHandle(name,{create}={}) {
      if (!saved.has(name)) {
        if (!create) throw Object.assign(Error(),{name:'NotFoundError'});
        saved.set(name,'');
      }
      return {name,async createWritable() {
        return {async write(blob) { saved.set(name,await blob.text()); },async close() {}};
      }};
    }};
  };
  const requests = [];
  page.fetch = async url => {
    requests.push(url);
    return new Response(bytes,{status:206,headers:{'Content-Length':'4','Content-Range':'bytes 0-3/4'}});
  };
  await e.downloadTo.onclick();
  await waitFor(()=>e.nameConflict.open,'expected a file name conflict dialog');
  assert.equal(e.conflictPath.textContent,'target/photo.txt');
  assert.equal(e.applyConflict.hidden,false);
  assert.equal(e.applyToBatch.checked,false);
  e.applyToBatch.checked = true;
  e.numberConflict.onclick();
  await waitFor(()=>saved.get('photo (2).txt') && !e.downloadAll.disabled,'expected both copies to finish');
  assert.deepEqual(requests,['/s/key/get/b?v='+sha256,'/s/key/get/c?v='+sha256]);
  assert.deepEqual([...saved],[['photo.txt','original'],['photo (1).txt','copy'],['photo (2).txt','copy']]);
  assert.equal(e.downloadAll.disabled,false);
  page.showDirectoryPicker = async () => ({getFileHandle:async()=>{ throw Error('permission'); }});
  await e.downloadTo.onclick();
  const row = e.transfers.children[2].children;
  await waitFor(()=>row[1].textContent==='保存','expected manual download after permission failure');
  assert.match(row[0].children[2].textContent,/手动下载/);
  let manual;
  page.downloadFile = copy => { manual = copy; };
  row[1].onclick();
  assert.equal(await manual.text(),'copy');
});

test('folder conflicts remember only the current batch and never overwrite a directory',async () => {
  const page = receiver(1);
  await settle();
  const e = page.elements;
  const files = new Map([['a.txt','old'],['b.txt','old']]);
  const folder = {name:'dest',async getFileHandle(name,{create}={}) {
    if (name==='dir') throw Object.assign(Error(),{name:'TypeMismatchError'});
    if (!files.has(name) && !create) throw Object.assign(Error(),{name:'NotFoundError'});
    return {name,async createWritable() {
      return {async write(data) { files.set(name,await data.text()); },async close() {}};
    }};
  }};
  const save = (name,batch) => page.saveInFolder(folder,new File(['new'],name),batch);
  const overwrite = {};
  const a = save('a.txt',overwrite), b = save('b.txt',overwrite);
  await settle();
  assert.equal(e.nameConflict.open,true);
  assert.equal(files.get('a.txt'),'old');
  e.applyToBatch.checked = true;
  e.overwriteConflict.onclick();
  assert.deepEqual(await Promise.all([a,b]),['a.txt','b.txt']);
  assert.deepEqual([...files.values()],['new','new']);
  const directory = save('dir',overwrite);
  await settle();
  assert.ok(e.overwriteConflict.disabled);
  e.numberConflict.onclick();
  assert.equal(await directory,'dir (1)');
  const skip = {};
  const first = save('a.txt',skip);
  await settle();
  assert.equal(e.applyToBatch.checked,false);
  e.applyToBatch.checked = true;
  e.cancelConflict.onclick();
  assert.equal(await first,null);
  assert.equal(await save('b.txt',skip),null);
  assert.equal(await save('fresh.txt',skip),'fresh.txt');
  const single = save('a.txt');
  await settle();
  assert.ok(e.nameConflict.open && e.applyConflict.hidden);
  e.nameConflict.close();
  assert.equal(await single,null);
});

test('upload error selection handles new errors and keyboard shortcuts independently',async () => {
  let copied;
  const page = receiver(1,{clipboard:{async writeText(text) { copied = text; }}});
  await settle();
  const e = page.elements;
  page.reportError('a');
  page.reportError('b');
  e.multiErrors.onclick();
  e.results.children[0].onclick({});
  page.reportError('c');
  assert.equal(e.errorCount.textContent,'已选 1');
  await e.copyErrors.onclick();
  assert.equal(copied,'b');
  page.events.keydown({ctrlKey:true,key:'a',preventDefault() {}});
  assert.equal(e.errorCount.textContent,'已选 3');
  page.events.keydown({key:'Escape'});
  assert.equal(e.multiErrors.hidden,false);
  e.results.children[0].onclick({ctrlKey:true});
  e.results.children[1].onclick({shiftKey:true});
  await e.copyErrors.onclick();
  assert.equal(copied,'c\nb');
  e.dismissErrors.onclick();
  assert.deepEqual(e.results.children.map(row=>!!row.removed),[true,true,false]);
});
