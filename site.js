(function () {
  var burger = document.querySelector('.burger'), drawer = document.getElementById('drawer');
  var behind = document.querySelectorAll('main, footer');

  function menu(open) {
    burger.setAttribute('aria-expanded', open);
    document.body.classList.toggle('menu-open', open);
    behind.forEach(function (part) { part.inert = open; });
  }
  burger.addEventListener('click', function () { menu(burger.getAttribute('aria-expanded') !== 'true'); });
  drawer.addEventListener('click', function (e) { if (e.target.closest('a')) menu(false); });
  matchMedia('(min-width: 881px)').addEventListener('change', function (e) { if (e.matches) menu(false); });
  addEventListener('pageshow', function (e) { if (e.persisted) menu(false); });

  var lang = document.querySelector('.lang');
  document.addEventListener('click', function (e) { if (lang.open && !lang.contains(e.target)) lang.open = false; });
  document.addEventListener('keydown', function (e) {
    if (e.key !== 'Escape') return;
    if (lang.open) { lang.open = false; lang.querySelector('summary').focus(); }
    if (document.body.classList.contains('menu-open')) { menu(false); burger.focus(); }
  });
  document.querySelectorAll('[data-lang]').forEach(function (a) {
    a.addEventListener('click', function () { try { localStorage.setItem('lang', a.dataset.lang); } catch (e) {} });
  });

  var viewer = document.querySelector('.viewer');
  if (viewer && viewer.showModal) {
    var picture = viewer.querySelector('img');
    document.querySelectorAll('[data-zoom]').forEach(function (a) {
      a.addEventListener('click', function (e) {
        e.preventDefault();
        picture.src = a.href;
        picture.alt = a.querySelector('img').alt;
        viewer.showModal();
      });
    });
    viewer.addEventListener('click', function () { viewer.close(); });
  }
})();
