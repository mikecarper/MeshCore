const status = document.getElementById('offline-status');
const install = document.getElementById('install-app');
const controls = document.getElementById('install-controls');
const help = document.getElementById('install-help');
const instructions = document.getElementById('install-instructions');
const standalone = matchMedia('(display-mode: standalone)');
const appleMobile = /iPhone|iPad|iPod/.test(navigator.userAgent) ||
  (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1);
const android = /Android/.test(navigator.userAgent);
let installPrompt;

function showInstallControls() {
  controls.hidden = standalone.matches || navigator.standalone === true;
}

if (appleMobile) {
  instructions.textContent = navigator.bluetooth
    ? 'In Bluefy, save this page as a bookmark for quick access. Open Bluefy to use Bluetooth. In Safari, you can add the page to your Home Screen for offline games.'
    : 'In Safari, tap Share, then Add to Home Screen. Turn on Open as Web App if offered, then tap Add. To favorite it, add a bookmark and choose Favorites. For Bluetooth, open this page in Bluefy.';
  if (!navigator.bluetooth) {
    document.getElementById('iphone-bluetooth').hidden = false;
  }
} else if (android) {
  instructions.textContent = 'In Chrome, open the menu, find the install or home-screen option, and choose Install.';
} else {
  help.querySelector('summary').textContent = 'Install or bookmark';
  instructions.textContent = 'Use your browser\'s install command, or bookmark this page.';
}

showInstallControls();
standalone.addEventListener('change', showInstallControls);
window.addEventListener('beforeinstallprompt', (event) => {
  event.preventDefault();
  installPrompt = event;
  install.hidden = false;
});
window.addEventListener('appinstalled', () => { controls.hidden = true; });

install.addEventListener('click', async () => {
  if (!installPrompt) return;
  const prompt = installPrompt;
  installPrompt = null;
  install.hidden = true;
  try {
    await prompt.prompt();
  } catch {
    help.open = true;
  }
});

async function saveOffline() {
  if (!('serviceWorker' in navigator)) {
    status.textContent = 'Offline storage is unavailable in this browser.';
    return;
  }
  const worker = await navigator.serviceWorker.register('./sw.js', { updateViaCache: 'none' });
  const installing = worker.installing;
  if (!worker.active && installing) {
    function checkDownload() {
      if (installing.state === 'redundant' && !worker.active) {
        status.textContent = 'Offline download failed. Reload while online to retry.';
      }
    }
    installing.addEventListener('statechange', checkDownload);
    checkDownload();
  }
  await navigator.serviceWorker.ready;
  status.textContent = 'Ready for offline play';
}

saveOffline().catch(() => {
  status.textContent = 'Could not prepare offline play. Reload while online to retry.';
});
