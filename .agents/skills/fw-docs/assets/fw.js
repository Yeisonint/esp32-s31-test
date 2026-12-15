/* fw-docs: live filter for API reference cards. */
(function () {
  document.addEventListener('input', function (e) {
    var f = e.target;
    if (!f.classList || !f.classList.contains('fw-filter')) { return; }
    var q = f.value.trim().toLowerCase(), scope = document.getElementById(f.getAttribute('data-scope')) || document;
    var shown = 0;
    scope.querySelectorAll('.fn-card').forEach(function (c) {
      var ok = !q || c.textContent.toLowerCase().indexOf(q) >= 0;
      c.classList.toggle('fw-hide', !ok);
      if (ok) { shown++; }
    });
    var n = document.getElementById(f.getAttribute('data-count'));
    if (n) { n.textContent = q ? shown + ' match(es)' : ''; }
  });
})();
