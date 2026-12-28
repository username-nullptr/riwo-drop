// Shared by the desktop render thread and the receiver's worker. Only this
// bundled code is evaluated. File contents enter as data and leave as escaped HTML.
function structuredPreview(text,type,dark) {
  const escape = value => value.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
  const output = [];
  let length = 0;
  function emit(value) {
    length += value.length;
    if (length>4*1024*1024) throw RangeError();
    output.push(value);
  }
  if (text.length>2*1024*1024) throw RangeError();
  if (type==='csv' || type==='tsv') {
    const separator = type==='csv' ? ',' : '\t';
    let row = 0, column = 0, width = 0, start = 0, quoted = false, closing = false;
    emit('<table border="1" cellspacing="0" cellpadding="5" style="border-color:#888888">');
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
      if (c===undefined && start===i && !column) break;
      if (column===0) emit('<tr>');
      width = Math.max(width,++column);
      // Also bound the rectangular layout of ragged tables in QTextDocument.
      if (width>128 || width*(row+1)>16000 || i-start>32768) throw RangeError();
      const field = closing ? text.slice(start+1,i-1).replace(/""/g,'"') : text.slice(start,i);
      const tag = row ? 'td' : 'th';
      emit('<'+tag+' style="white-space:pre">'+escape(field).replace(/\r\n?|\n/g,'<br>')+'</'+tag+'>');
      closing = false;
      if (c!==separator) {
        emit('</tr>');
        ++row;
        column = 0;
        if (c==='\r' && text[i+1]==='\n') ++i;
      }
      start = i+1;
    }
    if (quoted || !row) throw SyntaxError();
    emit('</table>');
  } else {
    const key = dark ? '#93c5fd' : '#1d4ed8', str = dark ? '#86efac' : '#116343';
    const literal = dark ? '#fdba74' : '#9a3412';
    let lines = 0;
    function newline(depth) {
      if (++lines>24000) throw RangeError();
      emit('\n'+'  '.repeat(depth));
    }
    // Validate, then format the original tokens. Re-serializing the parsed
    // values would round large integers and discard duplicate object keys.
    function format(source) {
      JSON.parse(source);
      let depth = 0, previous = '';
      for (let i=0; i<source.length; ++i) {
        const c = source[i];
        if (/\s/.test(c)) continue;
        const open = previous==='[' || previous==='{';
        if (c===']' || c==='}') {
          --depth;
          if (!open) newline(depth);
          emit(c);
        } else {
          if (open || previous===',') newline(depth);
          if (c==='[' || c==='{') {
            if (++depth>96) throw RangeError();
            emit(c);
          } else if (c===':' || c===',') emit(c===':' ? ': ' : ',');
          else {
            const begin = i;
            let color = literal;
            if (c==='"') {
              while (++i<source.length && source[i]!=='"') if (source[i]==='\\') ++i;
              let next = i+1;
              while (next<source.length && /\s/.test(source[next])) ++next;
              color = source[next]===':' ? key : str;
            } else {
              while (i+1<source.length && /[a-z0-9+.\-E]/.test(source[i+1])) ++i;
            }
            if (i-begin>65536) throw RangeError();
            emit('<span style="color:'+color+'">'+escape(source.slice(begin,i+1))+'</span>');
          }
        }
        previous = c;
      }
    }
    emit('<pre>');
    if (type==='json') format(text);
    else {
      let count = 0;
      for (const line of text.split(/\r\n?|\n/)) {
        if (!line.trim()) continue;
        if (count++) newline(0);
        format(line);
      }
      if (!count) throw SyntaxError();
    }
    emit('</pre>');
  }
  return output.join('');
}
