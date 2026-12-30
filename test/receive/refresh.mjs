import assert from 'node:assert/strict';
import { test } from 'node:test';
import { File } from 'node:buffer';
import { file, receiver, settle } from './fixture.mjs';

test('count badges, exact totals and 50-item pages stay independent across updates',async () => {
  const page = receiver(1);
  const rows = Array.from({length:101},(_,i) => ({...file,id:String(i)}));
  page.files = [...rows,...rows.slice(0,51).map(f=>({...f,mine:true,id:'mine-'+f.id}))];
  await settle();
  const {files,tabs,pager} = page.elements;
  const first = () => files.children[0].children[2];
  const count = () => tabs.children[1].children[0]?.textContent;
  assert.equal(count(),'99+');
  assert.equal(tabs.children[1].title,'共 101 项');
  assert.equal(pager.children[0].textContent,'共 101 项');
  assert.equal(files.children.length,50);
  assert.equal(pager.children[1].disabled,true);
  assert.equal(first().href,'/s/key/get/0');
  pager.children[3].onclick();
  assert.equal(first().href,'/s/key/get/50');
  assert.equal(files.children.length,50);
  pager.children[3].onclick();
  assert.equal(files.children.length,1);
  assert.equal(first().href,'/s/key/get/100');
  assert.equal(pager.children[3].disabled,true);
  tabs.children[0].onclick();
  assert.equal(files.children.length,50);
  pager.children[3].onclick();
  assert.equal(files.children.length,1);
  assert.equal(first().title,'取消分享');
  tabs.children[1].onclick();
  assert.equal(pager.children[2].textContent,'3 / 3');
  page.files = rows.slice(0,100);
  await page.socket.onmessage();
  assert.equal(count(),'99+');
  assert.equal(pager.children[0].textContent,'共 100 项');
  assert.equal(pager.children[2].textContent,'2 / 2');
  assert.equal(first().href,'/s/key/get/50');
  page.files = rows.slice(0,99);
  await page.socket.onmessage();
  assert.equal(count(),'99');
  assert.equal(files.children.length,49);
  pager.children[1].onclick();
  assert.equal(first().href,'/s/key/get/0');
  page.files = rows.slice(0,50);
  await page.socket.onmessage();
  assert.equal(pager.hidden,true);
  assert.equal(files.children.length,50);
  page.files = [];
  await page.socket.onmessage();
  assert.equal(count(),undefined);
});

test('the web client sends files above the former size and total limits',async () => {
  const page = receiver(1);
  await settle();
  const sent = [];
  page.send = async file => { sent.push(file.size); return 'item'+sent.length; };
  page.storeShare = async () => {};
  const sizes = [256*1024**2+1,1024**3+1];
  await page.upload({files:sizes.map(size => ({size,name:size+'.bin'}))});
  assert.deepEqual(sent,sizes);
  assert.equal(page.elements.message.textContent,'');
  assert.doesNotMatch(page.elements.hint.textContent,/256|1 GiB/);
});

test('one unshare button for local files, even with new uploads disabled',async () => {
  const page = receiver(1);
  await settle();
  let removed = false;
  page.fetch = async (path,options) => {
    if (path==='/s/key/remove/abc') {
      assert.equal(options.method,'POST');
      assert.match(options.headers['X-Riwo-Client'],/^[0-9a-f]{32}$/);
      removed = true;
      return {ok:true};
    }
    assert.equal(path,'/s/key/files');
    return {ok:true,json:async () => ({uploads:false,files:removed ? [] : [{...file,mine:true}]})};
  };
  await page.socket.onmessage();
  assert.equal(page.elements.choices.hidden,true);
  assert.equal(page.elements.hint.textContent,'此链接仅支持下载。');
  page.elements.tabs.children[0].onclick();
  const row = page.elements.files.children[0];
  assert.equal(row.children.length,4);
  assert.equal(row.children[3].children[1].textContent,'在线查看');
  assert.equal(row.oncontextmenu,undefined);
  const unshare = row.children[2];
  assert.equal(unshare.tag,'button');
  assert.equal(unshare.title,'取消分享');
  assert.equal(unshare.children[0].tag,'svg');
  await unshare.onclick();
  await settle();
  assert.equal(removed,true);
  assert.match(page.elements.files.children[0].textContent,/暂无本机分享/);
});

test('repeated unshare joins the pending removal, permits retry and ignores a stale row',async () => {
  const page = receiver(1);
  await settle();
  const mine = {...file,mine:true};
  page.updateFiles([mine]);
  let posts = 0, finish;
  page.fetch = async (url,options) => {
    if (options.method!=='POST') return {ok:true,json:async () => ({files:[]})};
    ++posts;
    return new Promise(resolve => finish = resolve);
  };
  const burst = () => Promise.all(Array.from({length:20},() => page.unshare(mine)));
  const failed = burst();
  assert.equal(posts,1);
  finish({ok:false});
  await failed;
  const retried = burst();
  assert.equal(posts,2);
  finish({ok:true});
  await retried;
  await page.unshare(mine);
  assert.equal(posts,2);
});

test('manual refreshes share one request and a notification burst queues one fresh manifest',async () => {
  const page = receiver(1);
  await settle();
  let reads = 0, finish;
  page.fetch = async (_, {signal}) => {
    if (++reads===1) return new Promise(resolve => {
      finish = () => {
        assert.equal(signal.aborted,false);
        resolve({ok:true,json:async () => ({files:[],uploads:false})});
      };
    });
    return {ok:true,json:async () => ({files:[file],uploads:true})};
  };
  const clicks = Array.from({length:20},() => page.elements.refresh.onclick());
  assert.ok(clicks.every(task => task===clicks[0]));
  for (let i=0;i<20;++i) page.socket.onmessage();
  assert.equal(reads,1);
  finish();
  await Promise.all(clicks);
  assert.equal(reads,2);
  assert.equal(page.elements.files.children[0].className,'file');
  assert.equal(page.timers.size,1);
});

test('refresh works with uploads enabled and polling pauses in background', async () => {
  const page = receiver(1);
  await settle();
  assert.equal(page.elements.refresh.hidden, false);
  page.files = [file];
  page.elements.refresh.onclick();
  await settle();
  assert.equal(page.elements.files.children[0].className, 'file');
  page.document.hidden = true;
  page.events.visibilitychange();
  assert.equal(page.timers.size, 0);
  page.files = [];
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.match(page.elements.files.children[0].textContent, /等待/);
});

test('a transient failure keeps existing links and retries the list', async () => {
  const page = receiver(1);
  await settle();
  page.files = [file];
  page.socket.onmessage();
  await settle();
  const row = page.elements.files.children[0];
  assert.equal(row.className, 'file');
  const fetch = page.fetch;
  page.fetch = async () => { throw Error('offline'); };
  page.socket.onmessage();
  await settle();
  assert.equal(page.elements.files.children[0], row);
  assert.equal(page.elements.choices.hidden, false);
  page.fetch = fetch;
  page.files = [];
  await page.tick();
  assert.match(page.elements.files.children[0].textContent, /等待/);
});

test('screen lock and Wi-Fi loss keep the last list until the receiver is online again', async () => {
  const page = receiver(1);
  page.files = [file];
  await settle();
  const {files,status} = page.elements;
  const row = files.children[0], fetch = page.fetch, old = page.socket;
  page.document.hidden = true;
  page.events.visibilitychange();
  page.fetch = async () => { throw Error('offline'); };
  old.readyState = 3;
  old.onclose();
  await settle();
  assert.equal(files.children[0],row);
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.equal(files.children[0],row);
  assert.match(status.textContent,/重试/);
  assert.notEqual(page.socket,old);
  page.files = [{...file,name:'更新.txt'}];
  page.fetch = fetch;
  page.events.online();
  await settle();
  assert.equal(files.children[0].children[0].children[0].textContent,'更新.txt');
  assert.match(status.textContent,/已连接/);
  assert.equal(page.timers.size,1);
});

test('waking up renews a silent socket and restores only missing local shares without switching tabs', async () => {
  const page = receiver(1);
  await settle();
  let uploads = true;
  page.fetch = async () => ({ok:true,json:async () => ({host:'pc',files:page.files,uploads})});
  await page.refresh();
  const sent = [];
  page.send = async (blob,id) => {
    sent.push(id);
    page.files = [...page.files,{...file,name:blob.name,mine:true,id}];
    return id;
  };
  await page.upload({files:[new File(['aaa'],'a.txt'),new File(['bbb'],'b.txt')]});
  await settle();
  const old = page.socket;
  page.elements.tabs.children[1].onclick();
  page.document.hidden = true;
  page.events.visibilitychange();
  uploads = false;
  page.files = [file,page.files[1]];
  page.document.hidden = false;
  page.events.visibilitychange();
  await settle();
  assert.equal(old.readyState,3);
  assert.notEqual(page.socket,old);
  assert.equal(sent.length,2);
  uploads = true;
  await page.socket.onmessage();
  await settle();
  assert.deepEqual(sent,[sent[0],sent[1],sent[0]]);
  assert.equal(page.elements.tabs.children[1].attributes['aria-pressed'],'true');
  assert.equal(page.elements.tabs.children[0].children[0].textContent,'2');
  page.events.online();
  await settle();
  assert.equal(sent.length,3);
});

test('a suspended request cannot change the list after pagehide, and expired links do clear it', async () => {
  const page = receiver(1);
  page.files = [file];
  await settle();
  const row = page.elements.files.children[0];
  let complete;
  page.fetch = () => new Promise(resolve => complete = resolve);
  page.elements.refresh.onclick();
  page.events.pagehide();
  complete({ok:true,json:async () => ({files:[],uploads:true})});
  await settle();
  assert.equal(page.elements.files.children[0],row);
  assert.equal(page.timers.size,0);
  page.fetch = async () => ({ok:false,status:410});
  page.events.pageshow();
  await settle();
  assert.match(page.elements.status.textContent,/失效/);
  assert.match(page.elements.files.children[0].textContent,/等待/);
  assert.equal(page.timers.size,0);
});

test('resume or focus alone restarts HTTP polling even without a WebSocket', async () => {
  const page = receiver(1);
  await settle();
  page.WebSocket = undefined;
  page.events.freeze();
  page.files = [file];
  page.events.resume();
  await settle();
  assert.equal(page.elements.files.children[0].className,'file');
  page.document.hidden = true;
  page.events.visibilitychange();
  assert.equal(page.timers.size,0);
  page.document.hidden = false;
  page.files = [];
  page.events.focus();
  await settle();
  assert.match(page.elements.files.children[0].textContent,/等待/);
  assert.equal(page.timers.size,1);
});

test('a retry after network loss restores a local share even without browser lifecycle events', async () => {
  const page = receiver(1);
  await settle();
  const fetch = async () => ({ok:true,json:async () => ({host:'pc',files:page.files,uploads:true})});
  page.fetch = fetch;
  await page.refresh();
  let count = 0;
  page.send = async (blob,id) => {
    ++count;
    page.files = [{...file,mine:true,id}];
    return id;
  };
  await page.upload({files:[new File(['data'],file.name)]});
  await settle();
  const row = page.elements.files.children[0];
  page.fetch = async () => { throw Error('offline'); };
  await page.tick(15000);
  assert.equal(page.elements.files.children[0],row);
  page.files = [];
  page.fetch = fetch;
  await page.tick(5000);
  assert.equal(count,2);
  assert.equal(page.elements.files.children[0].className,'file');
  await page.tick(15000);
  assert.equal(count,2);
});

test('a late response cannot replace a newer list or cancel its timer', async () => {
  const page = receiver(1);
  await settle();
  const fetch = page.fetch;
  let complete;
  page.fetch = () => new Promise(resolve => complete = resolve);
  page.elements.refresh.onclick();
  page.fetch = fetch;
  page.files = [file];
  page.socket.onmessage();
  await settle();
  complete({ok:true, json:async () => ({files:[], uploads:false})});
  await settle();
  assert.equal(page.elements.files.children[0].className, 'file');
  assert.equal(page.timers.size, 1);
});

test('a stalled request times out and an expired link stops polling', async () => {
  const page = receiver(0);
  await settle();
  page.fetch = (_, {signal}) => new Promise((resolve, reject) =>
    signal.addEventListener('abort', () => reject(Error('timeout'))));
  page.elements.refresh.onclick();
  await page.tick();
  assert.match(page.elements.status.textContent, /重试/);
  page.fetch = async () => ({ok:false, status:404});
  await page.tick();
  assert.match(page.elements.status.textContent, /失效/);
  assert.equal(page.timers.size, 0);
});
