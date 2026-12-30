import assert from 'node:assert/strict';
import { test } from 'node:test';
import { webcrypto } from 'node:crypto';
import { File } from 'node:buffer';
import { file, receiver, settle } from './fixture.mjs';

test('upload speed spans parts, excludes the restored prefix and resets after pause and stop',async () => {
  const page = receiver(1);
  await settle();
  const chunk = 1024*1024;
  let xhr, offset = chunk;
  page.fetch = async url => ({ok:true,json:async () =>
    url.endsWith('/files') ? {files:[],uploads:true} : {offset}});
  page.XMLHttpRequest = class {
    upload = {};
    open() {}
    setRequestHeader() {}
    send() { xhr = this; }
    abort() { this.onabort(); this.onloadend(); }
    progress(loaded) { this.upload.onprogress({lengthComputable:true,loaded}); }
  };
  const pending = page.upload({files:[new File([new Uint8Array(3*chunk)],'upload.bin')]});
  await settle();
  const {uploadSpeed,percent,totalDownloadSpeed,pauseUpload,stop} = page.elements;
  xhr.progress(chunk/2);
  xhr.progress(chunk);
  xhr.status = 202;
  offset += chunk;
  xhr.responseText = String(offset);
  xhr.onload();
  xhr.onloadend();
  await settle();
  xhr.progress(chunk/4);
  page.now = 500;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 2.5 MiB/s');
  assert.equal(percent.textContent,'75% · 2.3 MiB / 3.0 MiB');
  assert.equal(totalDownloadSpeed.textContent,'');
  page.now = 1000;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 0 B/s');
  pauseUpload.onclick();
  await settle();
  assert.equal(uploadSpeed.textContent,'');
  assert.equal(page.interval,null);
  page.now = 8000;
  pauseUpload.onclick();
  await settle();
  xhr.progress(1024);
  page.now += 500;
  page.interval();
  assert.equal(uploadSpeed.textContent,'↑ 2.0 KiB/s');
  xhr.progress(chunk);
  assert.equal(percent.textContent,'等待电脑确认…');
  assert.equal(uploadSpeed.textContent,'');
  stop.onclick();
  assert.equal(await pending,false);
  assert.equal(page.interval,null);
});

test('protection colors distinguish an interruption from overwriting a newer share',async () => {
  const page = receiver(1);
  const {preview,previewBody,previewSave,editWarning,editWarningTitle,acceptEditWarning,cancelEditWarning,
    editConflict,forceEdit} = page.elements;
  const own = {...file,mine:true,textFile:true,name:'shared.txt'};
  page.fetch = async url => url.endsWith('/files') ?
    {ok:true,json:async()=>({host:'pc',uploads:true,files:[own]})} :
    new Response('test',{headers:{'Content-Length':4}});
  await page.refresh();
  await page.showPreview(own);
  const editor = previewBody.children[0];
  editor.value = 'draft';
  editor.oninput();
  const uploads = [];
  page.upload = async input => { uploads.push(input); return true; };
  page.socket.onmessage({data:JSON.stringify({type:'readers',id:own.id,rows:[
    {ip:'192.168.1.5',connections:2},{ip:'192.168.1.6',connections:0}
  ]})});
  await previewSave.onclick();
  assert.ok(editWarning.open);
  assert.match(editWarningTitle.textContent,/1 个节点正在访问.*中断访问/);
  assert.equal(acceptEditWarning.attributes['data-protection'],'warning');
  cancelEditWarning.onclick();
  assert.ok(preview.open && !editWarning.open);
  assert.equal(uploads.length,0);
  await previewSave.onclick();
  page.updateFiles([{...own,sha256:'new'}]);
  assert.ok(editWarning.open && !editConflict.open);
  await acceptEditWarning.onclick();
  assert.ok(editConflict.open && !editWarning.open);
  assert.equal(uploads.length,0);
  await forceEdit.onclick();
  assert.ok(editWarning.open);
  assert.equal(acceptEditWarning.attributes['data-protection'],'danger');
  await acceptEditWarning.onclick();
  assert.equal(uploads.length,1);
  assert.equal(uploads[0].replace.sha256,'new');
  assert.equal(await uploads[0].files[0].text(),'draft');
  assert.ok(!preview.open && !editWarning.open);

  page.updateFiles([own]);
  await page.showPreview(own);
  const next = previewBody.children[0];
  next.value = 'keep';
  next.oninput();
  await previewSave.onclick();
  page.updateFiles([]);
  await acceptEditWarning.onclick();
  assert.ok(preview.open && !editWarning.open);
  assert.equal(next.value,'keep');
  assert.equal(uploads.length,1);
  assert.match(page.elements.previewError.textContent,/分享已失效/);
  page.elements.previewClose.onclick();
  acceptEditWarning.onclick();
  assert.ok(!preview.open && !editWarning.open);
});

test('an externally changed shared draft offers reload or force save and marks only actual edits',async () => {
  const page = receiver(1);
  const {previewBody,previewSave,editStar,editConflict,reloadEdit,forceEdit} = page.elements;
  let disk = 'first';
  const row = () => ({...file,host:'pc',name:'a.json',mine:true,textFile:true,sha256:disk,size:disk.length});
  page.fetch = async url => url.endsWith('/files') ?
    {ok:true,json:async()=>({host:'pc',uploads:true,files:[row()]})} :
    new Response(disk,{headers:{'Content-Length':disk.length}});
  await page.refresh();
  await page.showPreview(row());
  const change = text => {
    const editor = previewBody.children.find(child => child.tag==='textarea');
    editor.value = text;
    editor.oninput();
  };
  change('draft');
  assert.equal(editStar.hidden,false);
  change('first');
  assert.equal(editStar.hidden,true);
  assert.equal(previewSave.disabled,true);
  change('draft');
  disk = 'other';
  page.updateFiles([row()]);
  assert.ok(editConflict.open);
  await reloadEdit.onclick();
  assert.equal(previewBody.children.find(child => child.tag==='textarea').value,disk);
  assert.equal(editStar.hidden,true);
  change('keep this');
  disk = 'newer';
  page.updateFiles([row()]);
  assert.ok(editConflict.open);
  let sent;
  page.upload = async input => { sent = input; return true; };
  await forceEdit.onclick();
  assert.equal(sent.replace.sha256,'newer');
  assert.equal(await sent.files[0].text(),'keep this');
});

test('owned CSV edits preserve source formatting and serve only the current content',async () => {
  const page = receiver(1);
  const sent = [], posts = [];
  page.socket.send = message => sent.push(message);
  const id = 'w'.repeat(24), request = 'r'.repeat(24);
  page.fetch = async (url,options) => {
    if (url.endsWith('/files'))
      return {ok:true,json:async () => ({host:'pc',onDemand:true,uploads:true,files:page.files})};
    assert.equal(url,'/s/key/publish');
    const meta = JSON.parse(options.body);
    posts.push(meta);
    page.files = [{...meta,id,host:'pc',mine:true,onDemand:true,textFile:meta.text}];
    return {status:201,text:async () => id};
  };
  await page.refresh();
  const first = '\ufeffA,B\r\n1,2\r\n';
  assert.equal(await page.upload({files:[new File([first],'table.csv')]}),true);
  await settle();
  await page.showPreview(page.files[0]);
  const {previewBody,previewSave,previewSourceTab,previewRenderedTab,previewRendered,previewFrame} = page.elements;
  assert.equal(page.elements.previewOrigin.textContent,'本机分享');
  assert.equal(previewSave.textContent,'保存到分享');
  assert.ok(previewFrame.hidden && previewSave.disabled);
  function changeCell(row,col,value) {
    const cell = previewRendered.children[0].children[0].children[row].children[col];
    cell.onclick();
    assert.equal(cell.children.length,0);
    cell.ondblclick();
    const input = cell.children[0];
    input.value = value;
    input.oninput();
    let prevented = false;
    const enter = {key:'Enter',preventDefault() { prevented = true; }};
    input.onkeydown({...enter,isComposing:true});
    assert.ok(!prevented && cell.children[0]===input);
    input.onkeydown(enter);
    assert.ok(prevented);
    assert.equal(cell.children.length,0);
    assert.equal(cell.textContent,value);
  }
  changeCell(1,0,'one,"two"');
  assert.ok(!previewSave.disabled);
  changeCell(1,0,'1');
  assert.ok(previewSave.disabled);
  changeCell(1,0,'one,"two"');
  previewSourceTab.onclick();
  const editor = previewBody.children[0];
  assert.equal(editor.tag,'textarea');
  assert.equal(editor.value.replace(/\r/g,''),'A,B\n"one,""two""",2\n');
  editor.value = 'A,B\n3,2\n';
  editor.oninput();
  previewRenderedTab.onclick();
  changeCell(1,1,'4');
  await previewSave.onclick();
  await settle();
  assert.equal(posts.length,2);
  assert.equal(posts[1].replace,posts[0].sha256);
  assert.equal(posts[1].note,'');
  const read = async ({sha256,size}) => {
    await page.socket.onmessage({data:JSON.stringify({type:'read',request,id,sha256,start:0,length:size})});
    return Buffer.from(await sent.at(-1).arrayBuffer()).subarray(24).toString();
  };
  assert.equal(await read(posts[0]),'');
  assert.equal(await read(posts[1]),'\ufeffA,B\r\n3,4\r\n');
});

test('a browser node only publishes metadata, then serves requested slices and reports upload speed',async () => {
  const page = receiver(1);
  const sent = [], posts = [];
  page.socket.send = message => sent.push(message);
  const bytes = Buffer.alloc(2*1024*1024+15,0xac);
  bytes[17] = 123;
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',bytes)).toString('hex');
  const id = 'b'.repeat(24), request = 't'.repeat(24);
  page.fetch = async (url,options) => {
    if (url.endsWith('/files'))
      return {ok:true,json:async () => ({host:'pc',onDemand:true,uploads:true,files:page.files})};
    if (url.endsWith('/remove/'+id)) { page.files = []; return {ok:true}; }
    assert.equal(url,'/s/key/publish');
    assert.ok(options.body.length<512);
    const meta = JSON.parse(options.body);
    posts.push(meta);
    page.files = [{...meta,id,host:'pc',mine:true,onDemand:true}];
    return {status:201,text:async () => id};
  };
  await page.refresh();
  const blob = new File([bytes],'live.bin');
  assert.equal(await page.upload({files:[blob]}),true);
  await settle();
  assert.equal(posts.length,1);
  assert.equal(posts[0].sha256,sha256);
  assert.equal(posts[0].size,bytes.length);
  assert.equal(posts[0].note,'');
  assert.ok(sent.every(entry => typeof entry==='string'));
  assert.deepEqual(JSON.parse(sent.at(-1)),[id]);
  const read = extra => page.socket.onmessage({data:JSON.stringify({
    type:'read',request,id,sha256,start:15,length:1024,...extra
  })});
  await read({sha256:'wrong'});
  assert.equal(sent.at(-1).size,24);
  await read({length:524289});
  assert.equal(sent.at(-1).size,24);
  await read();
  const answer = Buffer.from(await sent.at(-1).arrayBuffer());
  assert.equal(answer.subarray(0,24).toString(),request);
  assert.deepEqual(answer.subarray(24),bytes.subarray(15,1039));
  page.now = 500;
  page.interval();
  assert.equal(page.elements.sendSpeed.textContent,'↑ 2.0 KiB/s');
  assert.equal(page.elements.totalDownloadSpeed.textContent,'');
  assert.equal(page.elements.sending.hidden,false);
  await page.unshare(page.files[0]);
  await settle();
  assert.equal(page.elements.sending.hidden,true);
  await read();
  assert.equal(sent.at(-1).size,24);
});

test('when a direct browser connection fails only the missing ranges are fetched and verified',async () => {
  const page = receiver(1);
  await settle();
  const data = Buffer.alloc(1048576+13,5);
  const sha256 = Buffer.from(await webcrypto.subtle.digest('SHA-256',data)).toString('hex');
  const live = {...file,onDemand:true,sha256,size:data.length};
  const ranges = [];
  let offered = 0, saved;
  page.RTCPeerConnection = class {
    constructor({iceServers}) { assert.equal(iceServers.length,0); ++offered; }
    createDataChannel() { throw Error('unsupported'); }
    close() {}
  };
  page.fetch = async (url,options) => {
    assert.equal(url,'/s/key/get/abc?v='+sha256);
    const [start,end] = options.headers.Range.slice(6).split('-').map(Number);
    ranges.push([start,end]);
    return new Response(data.subarray(start,end+1),{status:206,headers:{
      'Content-Length':String(end-start+1),'Content-Range':'bytes '+start+'-'+end+'/'+data.length
    }});
  };
  page.downloadFile = copy => { saved = copy; };
  await page.startDownload(live);
  assert.equal(offered,1);
  assert.deepEqual(ranges,[[0,1048575],[1048576,data.length-1]]);
  assert.deepEqual(Buffer.from(await saved.arrayBuffer()),data);
});

test('sliced upload reconciles a lost acknowledgement and does not replay the accepted prefix',async () => {
  const page = receiver(1);
  await settle();
  const size = 1024*1024, blob = new File([new Uint8Array(size+11)],'test.bin');
  const ranges = [], ids = [];
  let offset = 0;
  page.fetch = async (url,init) => {
    if (url.endsWith('/files')) return {ok:true,json:async()=>({files:[],uploads:true})};
    assert.equal(url,'/s/key/upload');
    ids.push(init.headers['X-Riwo-Item']);
    return {ok:true,json:async()=>({offset})};
  };
  page.XMLHttpRequest = class {
    headers = {};
    upload = {};
    open(method) { assert.equal(method,'POST'); }
    setRequestHeader(key,value) { this.headers[key]=value; }
    send(part) {
      ids.push(this.headers['X-Riwo-Item']);
      ranges.push(this.headers['Content-Range']);
      offset += part.size;
      if (ranges.length===1) this.onerror();
      else { this.status=201; this.responseText='done'; this.onload(); }
      this.onloadend();
    }
  };
  const upload = page.upload({files:[blob]});
  await settle();
  assert.equal(page.elements.percent.textContent,'等待重连…');
  assert.equal(page.elements.uploadSpeed.textContent,'');
  await page.tick(1000);
  assert.equal(await upload,true);
  assert.deepEqual(ranges,['bytes 0-1048575/1048587','bytes 1048576-1048586/1048587']);
  assert.equal(new Set(ids).size,1);
});
