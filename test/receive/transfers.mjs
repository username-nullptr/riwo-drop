import assert from 'node:assert/strict';
import { test } from 'node:test';
import { webcrypto } from 'node:crypto';
import { File } from 'node:buffer';
import { file, receiver, settle } from './fixture.mjs';

test('large desktop downloads verify the full digest without Web Crypto and never save mixed data',async () => {
  const page = receiver(1);
  await settle();
  const size = 33*1024*1024;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',new Uint8Array(size))).toString('hex');
  page.crypto = {};
  let saves = 0, requests = 0;
  page.downloadFile = () => saves++;
  page.fetch = async (url,init) => {
    assert.equal(url,'/s/key/get/abc?v='+sha256);
    requests++;
    const [first,last] = init.headers.Range.substring(6).split('-').map(Number);
    const data = new Uint8Array(last-first+1);
    if (last===size-1) data[data.length-1]=42;
    return new Response(data,{status:206,headers:{'Content-Length':String(data.length),
      'Content-Range':'bytes '+first+'-'+last+'/'+size,'X-File-SHA256':sha256}});
  };
  await page.startDownload({...file,size,sha256});
  assert.equal(requests,33);
  assert.equal(saves,0);
  assert.match(page.elements.transfers.children[0].children[0].children[2].textContent,/校验失败/);
});

test('a changed final HEAD prevents saving even when every body byte was correct',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(4);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  let saved = false, checked = false;
  page.downloadFile = () => { saved=true; };
  const expected = page.readURL({...file,sha256,versioned:true});
  page.fetch = async (url,init) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    assert.equal(url,expected);
    if (init.method==='HEAD') {
      checked = true;
      return new Response(null,{status:200,headers:{'Content-Length':'4','X-File-SHA256':'b'.repeat(64)}});
    }
    return new Response(bytes,{status:206,headers:{'Content-Length':'4','Content-Range':'bytes 0-3/4','X-File-SHA256':sha256}});
  };
  await page.startDownload({...file,sha256,versioned:true});
  assert.ok(checked && !saved);
});

test('playing media releases the old source on replacement, and deletion stops the new one',async () => {
  const page = receiver(1);
  await settle();
  const first = {...file,name:'demo.mp4',videoType:'video/mp4',sha256:'a'.repeat(64)};
  const latest = {...first,sha256:'b'.repeat(64)};
  const create = page.document.createElement;
  page.document.createElement = tag => {
    const el = create(tag);
    if (tag==='video') Object.assign(el,{async play(){},pause(){this.paused=true;},
      removeAttribute(name){delete this[name];},load(){this.released=!this.src;}});
    return el;
  };
  page.updateFiles([first]);
  await page.showPreview(first);
  const {previewBody,previewError} = page.elements;
  const video = previewBody.children[0];
  assert.equal(video.src,'/s/key/get/abc?play=1&v='+first.sha256);
  page.updateFiles([latest]);
  assert.ok(video.paused && video.released);
  assert.match(previewError.textContent,/已更新/);
  assert.equal(previewBody.children[0].attributes['data-protection'],'notice');
  await previewBody.children[0].onclick();
  const second = previewBody.children[0];
  assert.equal(second.src,'/s/key/get/abc?play=1&v='+latest.sha256);
  page.updateFiles([],[{host:latest.host,id:latest.id,reason:'deleted'}]);
  assert.ok(second.paused && second.released);
  assert.match(previewError.textContent,/已删除/);
});

test('an open note holds a versioned reader until close, even after a reconnect',async () => {
  const page = receiver(1);
  await settle();
  const note = {...file,note:'text',versioned:true,sha256:'a'.repeat(64)};
  const node = new URL(page.readURL(note),'http://localhost').searchParams.get('node');
  assert.match(node,/^[0-9a-f]{32}$/);
  assert.notEqual(page.readURL(note),receiver(1).readURL(note),'each tab is a separate node');
  const views = [];
  let reads = 0;
  page.fetch = async (url,options) => {
    if (url.includes('/view?')) {
      const view = {url,options};
      views.push(view);
      return new Response(new ReadableStream({start(stream) {
        view.stream = stream;
        stream.enqueue(new Uint8Array([10]));
        options.signal.addEventListener('abort',() => stream.error(Error('closed')));
      }}));
    }
    ++reads;
    assert.equal(new URL(url,'http://localhost').searchParams.get('node'),node);
    return new Response('text',{headers:{'Content-Length':4,'X-File-SHA256':note.sha256}});
  };
  await page.showPreview(note);
  assert.equal(views.length,1);
  assert.equal(views[0].url,'/s/key/get/abc/view?v='+note.sha256+'&node='+node);
  assert.ok(!views[0].options.signal.aborted && page.elements.preview.open);
  views[0].stream.close();
  await settle();
  await page.tick(1000);
  assert.equal(views.length,2);
  assert.equal(views[1].url,views[0].url);
  assert.equal(reads,1);
  page.elements.previewClose.onclick();
  assert.ok(views[1].options.signal.aborted);
  await page.showPreview({...note,mine:true});
  assert.equal(views.length,2,'the publisher does not count its own preview');
  const url = 'http://192.168.1.6:9876/lan/source/get/abc';
  await page.showPreview({...note,url});
  assert.equal(views[2].url,url+'/view?v='+note.sha256+'&node='+node);
  assert.equal(views[2].options.credentials,'omit');
  assert.equal(views[2].options.referrerPolicy,'no-referrer');
  assert.equal(views[2].options.headers,undefined);
  page.events.pagehide();
  assert.ok(views[2].options.signal.aborted);
  await settle();
  assert.equal(page.timers.size,0);
});

test('publisher sees live reader counts in the list and preview, with IP details',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true,note:'text'};
  page.updateFiles([own]);
  page.elements.tabs.children[0].onclick();
  const btn = page.elements.files.children[0].children[0].children[1].children[0];
  assert.ok(btn.hidden);
  const msg = rows => page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows})});
  msg([{ip:'192.168.0.22',mode:'play',client:'app',since:1000,connections:3}]);
  assert.ok(!btn.hidden);
  const glyph = btn.children[0];
  assert.equal(glyph.tag,'svg');
  assert.equal(btn.textContent,'1');
  assert.equal(btn.title,'1 个节点正在访问');
  assert.equal(btn.attributes['aria-label'],btn.title);
  btn.onclick();
  assert.equal(page.elements.readerTitle.textContent,btn.title);
  const info = page.elements.readerList.children[0];
  assert.equal(info.children[0].textContent,'192.168.0.22');
  assert.match(info.children[1].textContent,/播放.*3 个连接/);
  const sameIP = {ip:'192.168.0.22',client:'web',mode:'preview',since:1000,connections:1,ports:[5050]};
  const tab = {...sameIP,node:'a'.repeat(32)};
  msg([tab,{...sameIP,node:'b'.repeat(32)}]);
  assert.equal(btn.title,'2 个节点正在访问','different tabs can also share one HTTP/2 socket');
  assert.equal(page.elements.readerTitle.textContent,btn.title);
  assert.equal(page.elements.readerList.children[0].children[0].textContent,'192.168.0.22:5050');
  const direct = page.track({...tab,id:own.id,type:'offer',preview:true},{close() {}});
  direct.touch();
  assert.equal(btn.textContent,'2','a direct transfer and its preview stream share a node');
  assert.match(page.elements.readerList.children[0].textContent,/2 个连接/);
  direct.close();
  msg([]);
  assert.equal(page.elements.readerTitle.textContent,'当前没有节点访问');
  assert.ok(btn.hidden);
  msg([{...tab,ports:[5050,5051],connections:2}]);
  assert.equal(page.elements.readerList.children[0].children[0].textContent,'192.168.0.22:5050, 5051');
  page.elements.closeReaders.onclick();
  await page.showPreview(own);
  assert.ok(!page.elements.previewReaders.hidden);
  assert.equal(page.elements.previewReaders.children[0].tag,'svg');
  assert.equal(page.elements.previewReaders.textContent,'1');
  assert.equal(page.elements.previewReaders.title,btn.title);
  msg([]);
  assert.ok(btn.hidden && page.elements.previewReaders.hidden);
  msg([{ip:'192.168.0.22',connections:1},{ip:'192.168.0.23',connections:1}]);
  assert.ok(!btn.hidden && !page.elements.previewReaders.hidden);
  assert.equal(btn.children[0],glyph);
  assert.equal(btn.textContent,'2');
  assert.equal(page.elements.previewReaders.textContent,'2');
});

test('a slow file list cannot hide or resurrect live visitors on a web share',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true};
  const visitor = {ip:'192.168.0.22',client:'app',mode:'preview',since:1000,connections:1};
  const delayedRefresh = async (rows,older) => {
    let respond;
    page.fetch = () => new Promise(resolve => { respond = resolve; });
    const pending = page.refresh();
    page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows})});
    respond({ok:true,json:async () => ({files:[own],uploads:true,readers:older})});
    await pending;
  };
  await delayedRefresh([visitor],{});
  page.elements.tabs.children[0].onclick();
  const count = () => page.elements.files.children[0].children[0].children[1].children[0];
  assert.equal(count().title,'1 个节点正在访问');
  page.elements.multiSelect.onclick();
  assert.equal(count().tag,'span');
  assert.ok(!count().hidden && !count().onclick);
  await delayedRefresh([],{[own.id]:[visitor]});
  assert.ok(count().hidden);
  page.elements.endSelection.onclick();
  assert.equal(count().tag,'button');
  assert.ok(count().hidden);
});

test('short desktop downloads remain briefly visible without blocking edits',async () => {
  const page = receiver(1);
  await settle();
  const own = {...file,mine:true,onDemand:true};
  page.updateFiles([own]);
  const command = {...own,type:'desktop',node:'c'.repeat(32),ip:'192.168.0.11',port:5088};
  const start = () => page.track(command,{close() {}});
  const rows = () => page.readersFor(own.id);
  start().close();
  assert.equal(rows().length,0,'an unused connection is not a visit');
  const transfer = start();
  transfer.touch();
  transfer.close();
  assert.equal(rows().length,1);
  assert.equal(rows()[0].connections,0);
  page.showReaders(own.id);
  assert.match(page.elements.readerList.textContent,/192\.168\.0\.11:5088.*桌面端.*下载.*刚刚访问/);
  const next = start();
  next.touch();
  assert.equal(rows().length,1);
  assert.equal(rows()[0].connections,1);
  await page.tick(1400);
  assert.equal(rows()[0].connections,1);
  next.close();
  await page.tick(1400);
  assert.equal(rows().length,0);
  const last = start();
  last.touch();
  last.close();
  page.stopServing(own.id);
  assert.equal(rows().length,0,'removing the share clears recent visits immediately');
});

test('download requests disjoint chunks, retries only a missing range and verifies assembled bytes',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(2*1024*1024+3);
  bytes[5]=1;
  bytes[1024*1024]=2;
  bytes[bytes.length-1]=3;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const ranges = [];
  let saved, failure = true;
  page.downloadFile = copy => { saved=copy; };
  page.fetch = async (url,init) => {
    assert.equal(init.credentials,'omit');
    assert.equal(init.headers['X-Riwo-Client'],undefined);
    const range = init.headers.Range;
    ranges.push(range);
    const [first,last] = range.substring(6).split('-').map(Number);
    if (first===1048576 && failure) { failure=false; throw Error(); }
    return new Response(bytes.slice(first,last+1),{status:206,headers:{
      'Content-Length':String(last-first+1),'Content-Range':'bytes '+first+'-'+last+'/'+bytes.length
    }});
  };
  const download = page.startDownload({...file,size:bytes.length,sha256});
  await settle();
  assert.equal(ranges.length,3);
  await page.tick(1000);
  await download;
  assert.equal(ranges.length,4);
  assert.equal(ranges[3],'bytes=1048576-2097151');
  assert.deepEqual(new Uint8Array(await saved.arrayBuffer()),bytes);
});

test('live rates count streamed data before a range finishes and clear on pause and stall',async () => {
  const page = receiver(1);
  await settle();
  page.fetch = async (url,{signal}) => {
    const bytes = new Uint8Array(url.endsWith('/a') ? 1024 : 2048);
    const body = new ReadableStream({start(controller) {
      controller.enqueue(bytes);
      signal.addEventListener('abort',() => controller.error(Error()));
    }});
    return new Response(body,{status:206,headers:{
      'Content-Length':'4096','Content-Range':'bytes 0-4095/4096'
    }});
  };
  const pending = ['a','b'].map(id => page.startDownload({...file,id,size:4096}));
  await settle();
  const [a,b] = page.elements.transfers.children;
  const speed = row => row.children[0].children[3].textContent;
  const total = page.elements.totalDownloadSpeed;
  page.now = 500;
  page.interval();
  assert.equal(speed(a),'↓ 2.0 KiB/s');
  assert.equal(speed(b),'↓ 4.0 KiB/s');
  assert.equal(total.textContent,'↓ 6.0 KiB/s');
  a.children[1].onclick();
  await settle();
  assert.equal(speed(a),'');
  assert.equal(total.textContent,speed(b));
  page.now = 1000;
  page.interval();
  assert.equal(total.textContent,'↓ 0 B/s');
  b.children[1].onclick();
  await Promise.all(pending);
  assert.equal(total.textContent,'');
  assert.equal(page.interval,null);
});

test('invalid range cannot produce a saved file',async () => {
  const page = receiver(1);
  await settle();
  let saved = false;
  page.downloadFile = () => { saved=true; };
  page.fetch = async () => new Response('abcd',{status:200});
  await page.startDownload({...file,sha256:'a'.repeat(64)});
  assert.equal(saved,false);
  assert.match(page.elements.transfers.children[0].children[0].children[2].textContent,/分片范围/);
});

test('pause and continue keep completed browser chunks and skip them on resume',async () => {
  const page = receiver(1);
  await settle();
  const bytes = new Uint8Array(1024*1024+7);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const requested = [];
  let saved;
  page.downloadFile = copy => { saved=copy; };
  page.fetch = async (url,{headers,signal}) => {
    requested.push(headers.Range);
    if (requested.length===2)
      return new Promise((_,reject) => signal.addEventListener('abort',() => reject(Error())));
    const [first,last] = headers.Range.slice(6).split('-').map(Number);
    return new Response(bytes.slice(first,last+1),{status:206,headers:{
      'Content-Length':String(last-first+1),'Content-Range':'bytes '+first+'-'+last+'/'+bytes.length
    }});
  };
  const download = page.startDownload({...file,size:bytes.length,sha256});
  await settle();
  const toggle = page.elements.transfers.children[0].children[1];
  toggle.onclick();
  await download;
  assert.equal(saved,undefined);
  assert.equal(toggle.textContent,'继续');
  await toggle.onclick();
  assert.deepEqual(requested,['bytes=0-1048575','bytes=1048576-1048582','bytes=1048576-1048582']);
  assert.equal(saved.size,bytes.length);
});

test('pausing a browser upload waits for explicit resume and queries the committed offset',async () => {
  const page = receiver(1);
  await settle();
  let statusChecks=0, sends=0;
  page.fetch = async url => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    ++statusChecks;
    return {ok:true,json:async()=>({offset:sends===0 ? 0 : 1048576})};
  };
  page.XMLHttpRequest = class {
    upload = {};
    open() {}
    setRequestHeader() {}
    abort() { this.onabort(); this.onloadend(); }
    send(part) {
      if (++sends===1) return;
      assert.equal(part.size,1);
      this.status=201;
      this.responseText='ok';
      this.onload();
      this.onloadend();
    }
  };
  const pending = page.upload({files:[new File([new Uint8Array(1048577)],'upload.bin')]});
  await settle();
  page.elements.pauseUpload.onclick();
  await settle();
  assert.equal(sends,1);
  assert.equal(page.elements.pauseUpload.textContent,'继续');
  page.elements.pauseUpload.onclick();
  assert.equal(await pending,true);
  assert.equal(statusChecks,2);
});

test('download all enqueues every page once and follows the live FIFO file limit',async () => {
  const page = receiver(1);
  await settle();
  const entries = Array.from({length:51},(_,i) => ({...file,id:String(i),sha256:'a'.repeat(64)}));
  entries.push({...entries[0],mine:true,id:'local'});
  let limit = 2;
  const starts = [], active = new Set();
  page.fetch = async (url,options) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:entries,maxTransfers:limit})};
    const id = url.split('?')[0].split('/').at(-1);
    starts.push(id);
    active.add(id);
    return new Promise((_,reject) => {
      options.signal.addEventListener('abort',() => { active.delete(id); reject(Error()); });
    });
  };
  await page.refresh();
  const {transfers,downloadAll,transferCount} = page.elements;
  downloadAll.onclick();
  downloadAll.onclick();
  await settle();
  assert.equal(transfers.children.length,51);
  assert.equal(downloadAll.disabled,true);
  assert.deepEqual(starts,['0','1']);
  assert.equal(transferCount.textContent,'传输中 2 / 2');
  assert.equal(transfers.children[2].children[0].children[2].textContent,'排队中 · 1');
  const toggle = i => transfers.children[i].children[1].onclick();
  toggle(0);
  await settle();
  assert.deepEqual([...active],['1','2']);
  toggle(0);
  assert.equal(starts.length,3);
  transfers.children[1].children[2].onclick();
  await settle();
  assert.deepEqual([...active],['2','0']);
  limit = 1;
  await page.refresh();
  await settle();
  assert.deepEqual([...active],['0']);
  limit = 3;
  await page.refresh();
  await settle();
  assert.deepEqual([...active],['0','2','3']);
  limit = 12;
  await page.refresh();
  await settle();
  assert.equal(active.size,12);
  assert.equal(transferCount.textContent,'传输中 12 / 12');
  limit = 0;
  await page.refresh();
  await settle();
  assert.equal(active.size,12);
});

test('a disconnected browser file yields its slot while it waits to retry',async () => {
  const page = receiver(1);
  await settle();
  const entries = ['a','b'].map(id=>({...file,id,sha256:id.repeat(64)}));
  const started = [];
  page.fetch = async (url,options) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:entries,maxTransfers:1})};
    started.push(url.split('?')[0].split('/').at(-1));
    if (started.length===1) throw Error();
    return new Promise((_,reject)=>options.signal.addEventListener('abort',()=>reject(Error())));
  };
  await page.refresh();
  page.elements.downloadAll.onclick();
  await settle();
  assert.deepEqual(started,['a','b']);
  await page.tick(1000);
  assert.deepEqual(started,['a','b']);
  page.elements.transfers.children[1].children[1].onclick();
  await settle();
  assert.deepEqual(started,['a','b','a']);
});
