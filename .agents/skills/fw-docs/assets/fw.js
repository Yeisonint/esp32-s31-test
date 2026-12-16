/* fw-docs interactive filter, collapsible C source viewer, and lightweight C syntax highlighting. */
(function () {
  var C_KW = new Set([
    'auto', 'break', 'case', 'const', 'continue', 'default', 'do', 'else', 'enum',
    'extern', 'for', 'goto', 'if', 'inline', 'register', 'restrict', 'return',
    'sizeof', 'static', 'struct', 'switch', 'typedef', 'union', 'volatile', 'while', 'NULL'
  ]);
  var C_TYPES = new Set([
    'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed', 'unsigned',
    'bool', 'size_t', 'ssize_t', 'int8_t', 'uint8_t', 'int16_t', 'uint16_t',
    'int32_t', 'uint32_t', 'int64_t', 'uint64_t', 'intptr_t', 'uintptr_t',
    'lv_display_t', 'lv_area_t', 'lv_obj_t', 'mbox_channel_id_t'
  ]);

  function esc(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }

  function highlightC(src) {
    var tok = /(\/\*[\s\S]*?\*\/|\/\/[^\n]*|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|^[ \t]*#[ \t]*[A-Za-z_]\w*[^\n]*|\b0[xX][0-9a-fA-F]+[uUlL]*\b|\b\d+[uUlL]*\b|\b[A-Za-z_]\w*\b)/gm;
    var out = '', last = 0, m;
    while ((m = tok.exec(src)) !== null) {
      if (m.index > last) { out += esc(src.slice(last, m.index)); }
      var t = m[0];
      if (t.indexOf('/*') === 0 || t.indexOf('//') === 0) {
        out += '<span class="cc">' + esc(t) + '</span>';
      } else if (t.charAt(0) === '"' || t.charAt(0) === "'") {
        out += '<span class="cs">' + esc(t) + '</span>';
      } else if (/^[ \t]*#/.test(t)) {
        out += '<span class="cp">' + esc(t) + '</span>';
      } else if (/^(?:0[xX]|\d)/.test(t)) {
        out += '<span class="cn">' + esc(t) + '</span>';
      } else if (C_KW.has(t)) {
        out += '<span class="ck">' + esc(t) + '</span>';
      } else if (C_TYPES.has(t)) {
        out += '<span class="ct">' + esc(t) + '</span>';
      } else {
        out += esc(t);
      }
      last = tok.lastIndex;
    }
    if (last < src.length) { out += esc(src.slice(last)); }
    return out;
  }

  function highlightPre(codeEl) {
    if (!codeEl || codeEl.getAttribute('data-hl') === '1') { return; }
    codeEl.innerHTML = highlightC(codeEl.textContent);
    codeEl.setAttribute('data-hl', '1');
  }

  window.fwHighlightScope = function (root) {
    (root || document).querySelectorAll('pre.c-src code').forEach(highlightPre);
  };

  function toggleFnCard(head) {
    var card = head.closest('.fn-card');
    if (!card) { return; }
    var panel = card.querySelector('.fn-code');
    if (!panel) { return; }
    var open = panel.classList.toggle('open');
    head.setAttribute('aria-expanded', open ? 'true' : 'false');
    var btn = head.querySelector('.code-toggle');
    if (btn) { btn.textContent = open ? '{ } Hide Source' : '{ } Source'; }
    if (open) { highlightPre(panel.querySelector('pre.c-src code')); }
  }

  function applyFilter(scopeId) {
    var scope = document.getElementById(scopeId);
    if (!scope) { return; }
    var input = document.querySelector('.fw-filter[data-scope="' + scopeId + '"]');
    var q = input ? input.value.trim().toLowerCase() : '';
    var activeBtn = document.querySelector('.fw-pill.on[data-scope="' + scopeId + '"]');
    var grp = activeBtn ? activeBtn.getAttribute('data-group') : 'all';

    var shown = 0;
    scope.querySelectorAll('.fn-card, .type-card').forEach(function (card) {
      var textOk = !q || card.textContent.toLowerCase().indexOf(q) >= 0;
      var grpOk = true;
      if (grp && grp !== 'all') {
        var cGrp = card.getAttribute('data-group') || '';
        grpOk = (cGrp === grp);
      }
      var ok = textOk && grpOk;
      card.classList.toggle('fw-hide', !ok);
      if (ok) { shown++; }
    });

    scope.querySelectorAll('details.api-file').forEach(function (det) {
      var any = det.querySelector('.fn-card:not(.fw-hide)') !== null;
      det.classList.toggle('fw-hide', !any);
      if (any && q) { det.open = true; }
    });
    scope.querySelectorAll('.api-app, .glossary-sec').forEach(function (sec) {
      var any = sec.querySelector('.fn-card:not(.fw-hide), .type-card:not(.fw-hide)') !== null;
      sec.classList.toggle('fw-hide', !any);
    });

    var cntEl = input ? document.getElementById(input.getAttribute('data-count')) : null;
    if (cntEl) {
      cntEl.textContent = (q || (grp && grp !== 'all')) ? (shown + ' shown') : '';
    }
  }
  window.fwApplyFilter = applyFilter;

  document.addEventListener('click', function (e) {
    if (e.target.closest && e.target.closest('a.type-link')) { return; }
    var head = e.target.closest && e.target.closest('.fn-head');
    if (head) {
      toggleFnCard(head);
      return;
    }
    var pill = e.target.closest && e.target.closest('.fw-pill');
    if (pill) {
      var scopeId = pill.getAttribute('data-scope');
      document.querySelectorAll('.fw-pill[data-scope="' + scopeId + '"]').forEach(function (b) {
        b.classList.toggle('on', b === pill);
      });
      applyFilter(scopeId);
    }
  });

  document.addEventListener('keydown', function (e) {
    if ((e.key === 'Enter' || e.key === ' ') && e.target.classList && e.target.classList.contains('fn-head')) {
      e.preventDefault();
      toggleFnCard(e.target);
    }
  });

  document.addEventListener('input', function (e) {
    var f = e.target;
    if (!f.classList || !f.classList.contains('fw-filter')) { return; }
    applyFilter(f.getAttribute('data-scope'));
  });

  document.addEventListener('toggle', function (e) {
    if (e.target && e.target.classList && e.target.classList.contains('type-src') && e.target.open) {
      highlightPre(e.target.querySelector('pre.c-src code'));
    }
  }, true);
})();
