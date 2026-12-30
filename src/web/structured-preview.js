// Used by QML and the receiver. Keep source offsets so that changing a cell
// does not reformat numbers, formulas, whitespace or quoting elsewhere.
function parseTable(text,type) {
  if (text.length>2*1024*1024) throw RangeError();
  const separator = type==='csv' ? ',' : '\t';
  const rows = [];
  let row = [], width = 0, start = 0, quoted = false, closing = false;
  for (let i=0; i<=text.length; ++i) {
    const c = text[i];
    if (quoted) {
      if (c==='"') {
        if (text[i+1]==='"') ++i;
        else { quoted = false; closing = true; }
      }
      continue;
    }
    if (c==='"' && i===start) { quoted = true; continue; }
    if (c!==separator && c!=='\r' && c!=='\n' && c!==undefined) {
      if (closing || c==='"') throw SyntaxError();
      continue;
    }
    if (c===undefined && start===i && !row.length) break;
    width = Math.max(width,row.length+1);
    if (width>128 || width*(rows.length+1)>16000 || i-start>32768) throw RangeError();
    const raw = closing ? text.slice(start+1,i-1).replace(/""/g,'"') : text.slice(start,i);
    const value = raw.replace(/\r\n?/g,'\n');
    row.push({start,end:i,quoted:closing,initial:value,value});
    closing = false;
    if (c!==separator) {
      rows.push(row);
      row = [];
      if (c==='\r' && text[i+1]==='\n') ++i;
    }
    start = i+1;
  }
  if (quoted || !rows.length) throw SyntaxError();
  return {text,rows,width,separator,changes:0};
}

function editCell(table,r,c,value) {
  const row = table.rows[r];
  const end = row[row.length-1].end;
  while (row.length<=c) row.push({extra:true,start:end,end,initial:'',value:''});
  const cell = row[c];
  if (cell.value!==cell.initial) --table.changes;
  cell.value = value;
  if (cell.value!==cell.initial) ++table.changes;
}

function withEndings(value,template,fallback) {
  if (!/[\r\n]/.test(value)) return value;
  const endings = /\r\n?|\n/g;
  let last = fallback || '\n', done = false;
  return value.replace(/\r\n?|\n/g,() => {
    if (!done) {
      const next = endings.exec(template);
      if (next) last = next[0];
      else done = true;
    }
    return last;
  });
}

function tableText(table) {
  if (!table.changes) return table.text;
  const output = [];
  const ending = (table.text.match(/\r\n?|\n/) || ['\n'])[0];
  let pos = 0;
  for (const row of table.rows) {
    let missing = 0;
    for (const cell of row) {
      if (cell.extra) ++missing;
      if (cell.value===cell.initial) continue;
      const start = cell.start;
      output.push(table.text.slice(pos,start),table.separator.repeat(missing));
      missing = 0;
      const value = withEndings(cell.value,table.text.slice(start,cell.end),ending);
      output.push(cell.quoted || value.includes(table.separator) || /["\r\n]/.test(value)
        ? '"'+value.replace(/"/g,'""')+'"' : value);
      pos = cell.end;
    }
  }
  output.push(table.text.slice(pos));
  return output.join('');
}

// Read-only tables are rendered off the UI thread as escaped markup.
function structuredPreview(text,type) {
  const table = parseTable(text,type);
  const output = ['<table border="1" cellspacing="0" cellpadding="5" style="border-color:#888888">'];
  let length = 0;
  for (let i=0; i<table.rows.length; ++i) {
    const tag = i ? 'td' : 'th';
    output.push('<tr>');
    for (const cell of table.rows[i]) {
      const value = cell.value.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\n/g,'<br>');
      const html = '<'+tag+' style="white-space:pre">'+value+'</'+tag+'>';
      length += html.length;
      if (length>4*1024*1024) throw RangeError();
      output.push(html);
    }
    output.push('</tr>');
  }
  output.push('</table>');
  return output.join('');
}

function codeType(name) {
  const dot = name.lastIndexOf('.');
  if (dot<0) return '';
  const ext = name.slice(dot+1).toLowerCase();
  if (/^(json|jsonl|ndjson)$/.test(ext)) return 'json';
  if (/^(xml|xsd|xsl|html?|xhtml|svg|vue|svelte)$/.test(ext)) return 'xml';
  if (/^(yaml|yml|toml|ini|conf|cfg|properties|env)$/.test(ext)) return 'config';
  if (/^(py|pyw|rb|sh|bash|zsh|ps1|r|pl|cmake)$/.test(ext)) return 'script';
  if (/^(sql|lua)$/.test(ext)) return 'sql';
  if (/^(js|mjs|cjs|jsx|ts|tsx|jsonc|json5|css|scss|less|c|cc|cpp|cxx|h|hh|hpp|hxx|cs|java|go|rs|php|swift|kt|kts|scala|dart|qml|gradle|proto)$/.test(ext)) return 'code';
  return '';
}

// Lex the original UTF-16 characters, including incomplete code while typing.
// Output is [continuation state, start, length, palette index, ...].
function codeSpans(line,type,previous) {
  const tokens = [0];
  const pattern = /"(?:\\.|[^"\\])*"?|'(?:\\.|[^'\\])*'?|`(?:\\.|[^`\\])*`?|<!--|<\/?[\w:.-]+|\/\*|\/\/|--|#|[a-zA-Z_$][\w$]*|-?\b(?:0[xX][\da-fA-F]+|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)/g;
  function block(start,offset,state) {
    const end = state===1 ? '*/' : '-->';
    const at = line.indexOf(end,offset);
    if (at<0) tokens[0] = state;
    pattern.lastIndex = at<0 ? line.length : at+end.length;
    tokens.push(start,pattern.lastIndex-start,3);
  }
  if (previous>0) block(0,0,previous);
  let m;
  while ((m=pattern.exec(line))) {
    const word = m[0], first = word[0];
    if ((word==='/*' && (type==='code' || type==='sql')) || (word==='<!--' && type==='xml')) {
      block(m.index,pattern.lastIndex,word==='/*' ? 1 : 2);
      continue;
    }
    if ((word==='//' && type==='code') || (word==='--' && type==='sql') ||
        (word==='#' && (type==='script' || type==='config'))) {
      tokens.push(m.index,line.length-m.index,3);
      break;
    }
    let k = pattern.lastIndex;
    while (k<line.length && (line[k]===' ' || line[k]==='\t')) ++k;
    const key = line[k]===':' || ((type==='xml' || type==='config') && line[k]==='=');
    let style;
    if (first==='"' || first==="'" || first==='`') style = key ? 0 : 1;
    else if (/^-?\d/.test(word) || /^(true|false|null|undefined|none|nil|yes|no)$/i.test(word)) style = 2;
    else if (type==='json') continue;
    else if (key || (first==='<' && type==='xml') || line[k]==='(') style = 0;
    else if (/^(as|async|await|break|case|catch|class|const|continue|def|default|delete|do|else|enum|export|extends|finally|fn|for|from|func|function|if|import|in|include|interface|lambda|let|namespace|new|of|package|pass|private|protected|public|raise|return|static|struct|switch|throw|try|type|using|var|void|while|yield|int|bool|char|string|double|select|where|and|or|not|join|insert|into|update|create|table|values|order|by|group|limit)$/i.test(word)) style = 4;
    else continue;
    tokens.push(m.index,word.length,style);
  }
  return tokens;
}
