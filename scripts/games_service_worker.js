const scope = new URL(self.registration.scope);
const prefix = `meshcore-games:${scope.pathname}:`;
const cacheName = prefix + offlineVersion;
const urls = new Set(offlineFiles.map((file) => new URL(file, scope).href));

self.addEventListener('install', (event) => {
  // Finish the entire download before this version can serve any offline requests.
  event.waitUntil(caches.open(cacheName).then((cache) => cache.addAll(
    [...urls].map((url) => new Request(url, { cache: 'reload' })),
  )));
});

self.addEventListener('activate', (event) => {
  event.waitUntil((async () => {
    for (const key of await caches.keys()) {
      if (key.startsWith(prefix) && key !== cacheName) await caches.delete(key);
    }
    await self.clients.claim();
  })());
});

self.addEventListener('fetch', (event) => {
  if (event.request.method !== 'GET') return;
  const url = new URL(event.request.url);
  url.search = '';
  const key = url.href === new URL('index.html', scope).href ? scope.href : url.href;
  if (!urls.has(key)) return;
  event.respondWith((async () => {
    const cache = await caches.open(cacheName);
    return await cache.match(key) ?? fetch(event.request);
  })());
});
