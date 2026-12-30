import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { webcrypto } from 'node:crypto';
import { File } from 'node:buffer';

const html = readFileSync(new URL('../../src/web/receive.html', import.meta.url), 'utf8')
  .replace(/\/\*((?:browser-[a-z]+|structured-preview))\*\//g,
    (_,name) => readFileSync(new URL('../../src/web/'+name+'.js',import.meta.url),'utf8'))
  .replace('/*marked*/',() => readFileSync(new URL('../../vendor/marked.umd.js',import.meta.url),'utf8'))
  .replace('/*sha256*/',() => readFileSync(new URL('../../vendor/sha256.umd.min.js',import.meta.url),'utf8'));
const file = {host:'pc',source:'Desktop',id:'abc', name:'演示 + #.txt', size:4, sha256:'hash'};
const settle = () => new Promise(resolve => setImmediate(resolve));

// Run the actual page scripts with a silent WebSocket and a controllable clock.
function receiver(readyState, navigator = {}, screen = {}, protocol = 'http:') {
  const timers = new Map(), events = {};
  const element = tag => ({
    tag, attributes:{}, style:{}, listeners:{},
    focus() {}, remove() { this.removed = true; },
    addEventListener(type,fn,options) {
      this.listeners[type] = fn;
      options?.signal?.addEventListener('abort',() => delete this.listeners[type]);
    },
    setAttribute(key,value) { this.attributes[key] = value; },
    removeAttribute(key) { delete this.attributes[key]; },
    children: [],
    append(...nodes) { this.children.push(...nodes); },
    prepend(...nodes) { this.children.unshift(...nodes); },
    set textContent(text) { this.children = []; this.text = text; },
    get textContent() {
      return (this.text || '')+this.children.map(child => typeof child==='string' ? child : child.textContent).join('');
    }
  });
  const elements = Object.fromEntries(Array.from(html.matchAll(/ id="([^"]+)"([^>]*)>/g),
    ([, id, attrs]) => [id, Object.assign(element(), {hidden:attrs.includes('hidden')})]));
  elements.readerDialog.showModal = function() { this.open = true; };
  elements.readerDialog.close = function() { this.open = false; };
  elements.preview.showModal = function() { this.open = true; };
  elements.preview.close = function() { this.open = false; this.onclose(); };
  elements.qrDialog.showModal = function() { this.open = true; };
  elements.qrDialog.close = function() { this.open = false; };
  for (const dialog of [elements.editConflict,elements.editWarning]) {
    dialog.showModal = function() { assert.ok(!this.open); this.open = true; };
    dialog.close = function() { this.open = false; };
  }
  elements.nameConflict.showModal = function() { assert.ok(!this.open); this.open = true; };
  elements.nameConflict.close = function(value) { this.open = false; this.returnValue = value; this.onclose(); };
  const pickers = Array.from(html.matchAll(/<button data-picker="([^"]+)"([^>]*)>/g),
    ([, picker, attrs]) => Object.assign(element('button'), {dataset:{picker},hidden:attrs.includes('hidden')}));
  const document = {
    hidden:false, createElement:element, getElementById:id => elements[id],
    createElementNS:(namespaceURI,tag) => Object.assign(element(tag),{namespaceURI}),
    querySelectorAll:selector => selector==='[data-picker]' ? pickers : [], addEventListener:(name, fn) => events[name] = fn
  };
  const page = {
    document, navigator, screen, pickers, location:{pathname:'/s/key', host:'localhost',protocol},
    addEventListener:(name, fn) => events[name] = fn,
    WebSocket:function(url) {
      return page.socket = {
        readyState,url,
        send(message) { this.sent = message; },
        close() { this.readyState = 3; }
      };
    },
    setTimeout(fn, ms) { timers.set(fn, ms); return fn; },
    clearTimeout(id) { timers.delete(id); },
    performance:{now:() => page.now}, now:0,
    setInterval(fn,ms) { page.interval = fn; return fn; },
    clearInterval(id) { if (page.interval===id) page.interval = null; },
    AbortController, crypto:webcrypto, TextDecoder, TextEncoder, Blob, File, URL,
    files:[],
    async fetch(path) {
      assert.equal(path, '/s/key/files');
      return {ok:true, json:async () => ({files:page.files, uploads:true})};
    },
    async tick(ms) {
      const next = [...timers].sort((a,b) => a[1]-b[1])[0];
      assert.ok(next, 'visible receiver stopped checking for files');
      if (ms) assert.equal(next[1], ms);
      timers.delete(next[0]);
      next[0]();
      await settle();
    },
    elements, events, timers
  };
  page.window = page;
  for (const [,script] of html.matchAll(/<script>([\s\S]*?)<\/script>/g))
    runInNewContext(script, page);
  return page;
}

function servePreview(data,options) {
  const range = options?.headers?.Range;
  if (!range) return new Response(data,{headers:{'Content-Length':data.length}});
  const [first,last] = range.slice(6).split('-').map(Number);
  return new Response(data.subarray(first,last+1),{status:206,headers:{
    'Content-Length':last-first+1,'Content-Range':'bytes '+first+'-'+last+'/'+data.length
  }});
}

export {file, receiver, servePreview, settle};
