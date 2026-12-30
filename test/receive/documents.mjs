import assert from 'node:assert/strict';
import { test } from 'node:test';
import { File } from 'node:buffer';
import { file, receiver, settle } from './fixture.mjs';

test('the browser edits its own note and exports a separate copy without replacing the share',async () => {
  const page = receiver(1);
  await settle();
  let saved, localId, download;
  const content = 'original';
  page.fetch = async path => path.endsWith('/files') ?
    {ok:true,json:async () => ({uploads:true,files:page.files,host:'pc'})} :
    new Response(saved,{headers:{'Content-Length':saved.size}});
  await page.refresh();
  page.send = async (blob,id,note,replace) => {
    if (localId) {
      assert.equal(id,localId);
      assert.equal(replace.sha256,page.files[0].sha256);
    }
    saved = blob;
    localId = id;
    page.files = [{...file,name:blob.name,size:blob.size,mine:true,note:note ? await blob.text() : '',
      textFile:true,sha256:'hash'+blob.size}];
    return file.id;
  };
  await page.upload({files:[new File([content],'note.txt')],note:true});
  await settle();
  await page.showPreview(page.files[0]);
  const {previewBody,previewSave,files} = page.elements;
  const editor = previewBody.children[0];
  assert.equal(editor.tag,'textarea');
  assert.equal(editor.wrap,'off');
  editor.value = '修改后的文字\n换行';
  editor.oninput();
  page.elements.previewClose.onclick();
  assert.ok(page.elements.editWarning.open);
  assert.equal(page.elements.acceptEditWarning.attributes['data-protection'],'danger');
  page.elements.cancelEditWarning.onclick();
  assert.ok(!page.elements.editWarning.open);
  assert.ok(page.elements.preview.open);
  assert.equal(previewSave.textContent,'保存');
  await previewSave.onclick();
  await settle();
  assert.equal(await saved.text(),editor.value);
  const original = page.files[0];
  page.prompt = () => 'export.txt';
  page.downloadFile = blob => { download=blob; };
  await files.children[0].children.at(-1).children[2].onclick();
  await settle();
  assert.equal(download.name,'export.txt');
  assert.equal(await download.text(),editor.value);
  assert.equal(page.files[0],original);
  assert.equal(page.files[0].note,editor.value);
  assert.equal(files.children[0].children[0].children[0].textContent,'修改后的文字 换行');
});

test('markup opens as source and renders offline without replacing the source or pager',async () => {
  let copied, requests = 0;
  const page = receiver(1,{clipboard:{writeText:async value=>{copied=value;}}});
  await settle();
  const {previewSourceTab:source,previewRenderedTab:render,previewRendered:panel,
    previewModes,previewBody,previewFrame,previewNext,previewCopy,previewPager,previewClose} = page.elements;
  async function open(name,text) {
    const data = Buffer.from(text);
    page.fetch = async () => {
      ++requests;
      return new Response(data,{headers:{'Content-Length':data.length}});
    };
    await page.showPreview({...file,name,size:data.length});
    assert.equal(previewFrame.hidden,false);
    assert.equal(previewModes.attributes['data-view'],undefined);
    assert.equal(panel.hidden,true);
    assert.equal(panel.children.length,0);
  }
  const markdown = '# Title\n\n- **First**\n\n'+'line\n'.repeat(13200)+'## Last page';
  await open('guide.Markdown',markdown);
  assert.equal(previewModes.hidden,false);
  assert.equal(source.attributes['aria-selected'],'true');
  const firstPage = markdown.split('\n').slice(0,2048).join('\n')+'\n';
  assert.equal(previewBody.children[0].textContent,firstPage);
  previewNext.onclick();
  previewBody.scrollTop = 60;
  render.onclick();
  assert.equal(previewModes.attributes['data-view'],'rendered');
  assert.equal(previewFrame.hidden,true);
  assert.equal(previewPager.hidden,true);
  assert.equal(panel.hidden,false);
  const frame = panel.children[0];
  assert.equal(panel.attributes['aria-busy'],'true');
  frame.listeners.load();
  assert.equal(panel.attributes['aria-busy'],undefined);
  assert.equal(frame.tag,'iframe');
  assert.equal(frame.attributes.sandbox,'');
  assert.match(frame.srcdoc,/<h1>Title<\/h1>/);
  assert.match(frame.srcdoc,/<strong>First<\/strong>/);
  assert.match(frame.srcdoc,/<h2>Last page<\/h2>/);
  await previewCopy.onclick();
  assert.equal(copied,markdown);
  source.onclick();
  assert.equal(previewModes.attributes['data-view'],'source');
  render.onclick();
  assert.equal(panel.children[0],frame);
  source.onclick();
  assert.equal(previewPager.hidden,false);
  assert.equal(previewBody.scrollTop,60);
  assert.equal(previewBody.children[0].textContent,markdown.slice(firstPage.length,firstPage.length+2048*5));
  assert.equal(requests,1);

  const html = '<h1>Preview</h1><script>throw Error()</script><img src="https://example.org/image">';
  await open('page.HTM',html);
  assert.equal(source.attributes['aria-selected'],'true');
  assert.equal(previewBody.children[0].textContent,html);
  render.onclick();
  const isolated = panel.children[0];
  assert.equal(isolated.attributes.sandbox,'');
  assert.equal(isolated.referrerPolicy,'no-referrer');
  assert.match(isolated.srcdoc,/default-src 'none'/);
  assert.ok(isolated.srcdoc.endsWith(html));
  await open('icon.svg','<svg xmlns="http://www.w3.org/2000/svg"/>');
  render.onclick();
  assert.equal(panel.children[0].tag,'img');
  assert.match(panel.children[0].src,/^blob:/);
  previewClose.onclick();
  assert.equal(panel.children.length,0);
  assert.equal(render.onclick,null);
  await open('log.txt',html);
  assert.equal(previewModes.hidden,true);
  assert.equal(requests,4);
});

test('read-only tables escape file data and fall back to source on invalid input',async () => {
  const page = receiver(1);
  await settle();
  const {previewRenderedTab,previewRendered,previewBody,previewError,previewFrame} = page.elements;
  async function render(name,text) {
    const data = Buffer.from(text);
    page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
    await page.showPreview({...file,name,size:data.length,textFile:true});
    assert.equal(previewBody.children[0].textContent,text);
    previewRenderedTab.onclick();
    return previewRendered.children[0]?.srcdoc;
  }
  const csv = await render('sample.CSV','name,value\r\n"a,b","one\n""two"""\r\n<b>,=1+1\r\n');
  assert.match(csv,/a,b<\/td>/);
  assert.match(csv,/one<br>"two"/);
  assert.match(csv,/&lt;b&gt;/);
  assert.match(csv,/=1\+1/);
  assert.equal((csv.match(/<tr>/g)||[]).length,3);
  assert.match(await render('data.tsv','A\tB\n1\t2'),/<th[^>]*>B<\/th>/);
  for (const [name,text] of [['bad.csv','a,"open'],['wide.tsv','a\t'.repeat(130)]]) {
    assert.equal(await render(name,text),undefined);
    assert.ok(!previewFrame.hidden && previewError.textContent.includes('纯文本'));
  }
});

test('code has one highlighted source view, retains incomplete input and never creates HTML from code',async () => {
  const page = receiver(1);
  await settle();
  const {previewModes,previewBody,previewSave,previewRenderedTab} = page.elements;
  for (const [name,text] of [
    ['file.json','{"id":9007199254740993,"id":1e-4,"tag":"<script>"}'],
    ['records.jsonl','{"x":1}\n{"y":2}'],['bad.ndjson','{"key":'],
    ['sample.ts','const items = [42]; // <img>'],['config.yaml','enable: true'],
    ['app.py','def main():\n  return "ok"'],['query.sql','SELECT 1 FROM records']
  ]) {
    const data = Buffer.from(text);
    page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
    await page.showPreview({...file,name,textFile:true,size:data.length});
    assert.ok(previewModes.hidden && !previewRenderedTab.onclick && previewSave.hidden);
    const pre = previewBody.children[0];
    assert.equal(pre.textContent,text);
    assert.ok(pre.children.some(n => n.className?.startsWith('syntax')));
    assert.ok(pre.children.every(n => typeof n==='string' || n.tag==='span'));
    await page.showPreview({...file,name,mine:true,textFile:true,size:data.length});
    const [overlay,editor] = previewBody.children;
    assert.ok(previewModes.hidden && !previewSave.hidden && previewSave.disabled);
    assert.equal(editor.value,text);
    editor.value += ' 42';
    editor.oninput();
    assert.equal(overlay.textContent,editor.value+'\n');
    assert.ok(!previewSave.disabled);
    editor.scrollLeft = 75;
    editor.onscroll();
    assert.equal(overlay.scrollLeft,75);
    editor.value = text;
    editor.oninput();
    assert.ok(previewSave.disabled);
  }
});

test('table selection, editing and line breaks are separate actions',async () => {
  const page = receiver(1);
  await settle();
  const text = 'name,value\r\nx,abc\r\n';
  page.fetch = async () => new Response(text,{headers:{'Content-Length':text.length}});
  await page.showPreview({...file,name:'rows.csv',mine:true,textFile:true,size:text.length});
  const {previewRendered,previewSourceTab,previewBody,previewSave,preview} = page.elements;
  const cell = previewRendered.children[0].children[0].children[1].children[1];
  cell.onclick();
  assert.ok(previewSave.disabled && !cell.children.length);
  cell.ondblclick();
  const input = cell.children[0];
  input.selectionStart = 1;
  input.selectionEnd = 2;
  input.setRangeText = (value,start,end,mode) => {
    assert.equal(mode,'end');
    input.value = input.value.slice(0,start)+value+input.value.slice(end);
  };
  let prevented = 0;
  const key = {key:'Enter',preventDefault(){++prevented;}};
  input.onkeydown({...key,altKey:true});
  assert.equal(input.value,'a\nc');
  assert.ok(!previewSave.disabled && cell.children[0]===input);
  input.onkeydown(key);
  assert.equal(prevented,2);
  assert.ok(preview.open && !cell.children.length && !previewSave.disabled);
  assert.equal(cell.textContent,'a\nc');
  cell.onkeydown({...key,key:'F2'});
  assert.equal(cell.children[0].value,'a\nc');
  cell.children[0].onblur();
  previewSourceTab.onclick();
  assert.equal(previewBody.children[0].value.replace(/\r/g,''),'name,value\nx,"a\nc"\n');
});

test('editable TSV keeps mixed endings, ragged fields and source pages after a cell is cleared',async () => {
  const page = receiver(1);
  await settle();
  const {previewRendered,previewSourceTab,previewNext,previewBody,previewSave,preview} = page.elements;
  const original = 'a\tb\r\n1\t"first\nlast"\r\n2\r\n'+'x\t02\r\n'.repeat(2049);
  const data = Buffer.from(original);
  page.fetch = async () => new Response(data,{headers:{'Content-Length':data.length}});
  await page.showPreview({...file,name:'rows.tsv',mine:true,textFile:true,size:data.length});
  const rows = previewRendered.children[0].children[0].children;
  function set(row,value) {
    const cell = rows[row].children[1];
    cell.ondblclick();
    const input = cell.children[0];
    input.value = value;
    input.oninput();
    input.onblur();
  }
  set(1,'');
  set(2,'x\t"y"');
  previewSourceTab.onclick();
  previewNext.onclick();
  assert.ok(previewBody.children[0].value.endsWith('x\t02\r\n'));
  let saved;
  page.upload = async input => { saved = input.files[0]; return true; };
  assert.ok(!previewSave.disabled);
  preview.onkeydown({key:'s',ctrlKey:true,preventDefault() {}});
  await settle();
  assert.equal(await saved.text(),original.replace('first\nlast','').replace('\n2\r\n','\n2\t"x\t""y"""\r\n'));
});

test('editable Markdown renders the latest draft and keeps unsaved text when switching views',async () => {
  const page = receiver(1);
  await settle();
  const {previewBody,previewRenderedTab,previewSourceTab,previewRendered,previewSave} = page.elements;
  page.fetch = async () => new Response('# old',{headers:{'Content-Length':5}});
  await page.showPreview({...file,name:'draft.md',size:5,textFile:true,mine:true});
  const editor = previewBody.children[0];
  for (const heading of ['first','second']) {
    editor.value = '# '+heading;
    editor.oninput();
    previewRenderedTab.onclick();
    assert.ok(previewRendered.children[0].srcdoc.includes('<h1>'+heading+'</h1>'));
    previewSourceTab.onclick();
    assert.equal(editor.value,'# '+heading);
    assert.ok(!previewSave.disabled);
  }
});
