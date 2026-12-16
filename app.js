(() => {
  const $ = (selector) => document.querySelector(selector);
  const messages = $('#messages');
  const form = $('#message-form');
  const input = $('#message-input');
  const status = $('#connection-status');
  const statusDot = $('#status-dot');
  const dialog = $('#settings-dialog');
  const roomInput = $('#room-input');
  const usernameInput = $('#username-input');
  const colors = ['#aaa1ff', '#81d5bb', '#f2b477', '#e88fa8', '#88b8ed', '#d5a1eb'];
  let room = localStorage.getItem('chatroom.room') || 'general';
  let username = localStorage.getItem('chatroom.username') || `Guest${Math.floor(100 + Math.random() * 900)}`;
  let stream;
  let retryTimer;
  const seen = new Set();

  function setRoom(value) {
    return (value || 'general').trim().toLowerCase().replace(/[^a-z0-9_-]/g, '').slice(0, 48) || 'general';
  }
  function setStatus(connected) {
    status.textContent = connected ? 'Connected' : 'Reconnecting…';
    statusDot.classList.toggle('offline', !connected);
  }
  function addMessage(message) {
    if (!message || seen.has(message.id)) return;
    seen.add(message.id);
    const row = document.createElement('article');
    row.className = 'message';
    const avatar = document.createElement('div');
    avatar.className = 'avatar';
    avatar.style.color = colors[Math.abs(hash(message.username)) % colors.length];
    avatar.textContent = (message.username || '?').slice(0, 1).toUpperCase();
    const body = document.createElement('div');
    body.className = 'message-body';
    const meta = document.createElement('div');
    meta.className = 'message-meta';
    const name = document.createElement('span');
    name.className = 'message-name';
    name.textContent = message.username || 'Guest';
    const time = document.createElement('time');
    time.className = 'message-time';
    const date = new Date((message.created_at || '').replace(' ', 'T') + (message.created_at?.endsWith('Z') ? '' : 'Z'));
    time.textContent = Number.isNaN(date.getTime()) ? '' : date.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    meta.append(name, time);
    const text = document.createElement('div');
    text.className = 'message-text';
    text.textContent = message.text || '';
    body.append(meta, text);
    row.append(avatar, body);
    messages.append(row);
    messages.scrollTop = messages.scrollHeight;
  }
  function hash(text) {
    let value = 0;
    for (const char of text || '') value = ((value << 5) - value + char.charCodeAt(0)) | 0;
    return value;
  }
  async function loadHistory() {
    const response = await fetch(`/api/messages?room=${encodeURIComponent(room)}`);
    if (!response.ok) throw new Error('Could not load message history');
    (await response.json()).forEach(addMessage);
  }
  function connect() {
    clearTimeout(retryTimer);
    if (stream) stream.close();
    stream = new EventSource(`/events?room=${encodeURIComponent(room)}`);
    stream.onopen = () => setStatus(true);
    stream.onerror = () => { setStatus(false); stream.close(); retryTimer = setTimeout(connect, 1800); };
    stream.addEventListener('message', (event) => {
      try { addMessage(JSON.parse(event.data)); } catch { /* Ignore malformed events. */ }
    });
  }
  async function joinRoom() {
    room = setRoom(roomInput.value);
    username = (usernameInput.value || '').trim().slice(0, 32) || 'Guest';
    localStorage.setItem('chatroom.room', room);
    localStorage.setItem('chatroom.username', username);
    $('#heading-room').textContent = room;
    $('#room-label').textContent = room;
    messages.replaceChildren();
    seen.clear();
    dialog.close();
    try { await loadHistory(); setStatus(true); }
    catch { setStatus(false); }
    connect();
    input.focus();
  }
  $('#change-room').addEventListener('click', () => {
    roomInput.value = room;
    usernameInput.value = username;
    dialog.showModal();
  });
  dialog.addEventListener('click', (event) => { if (event.target === dialog) dialog.close(); });
  $('#settings-form').addEventListener('submit', (event) => { event.preventDefault(); joinRoom(); });
  form.addEventListener('submit', async (event) => {
    event.preventDefault();
    const text = input.value.trim();
    if (!text) return;
    const button = form.querySelector('button');
    button.disabled = true;
    try {
      const response = await fetch('/api/messages', {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ room, username, text })
      });
      if (!response.ok) throw new Error('Message could not be sent');
      input.value = '';
      input.focus();
    } catch (error) {
      status.textContent = error.message;
      setTimeout(() => setStatus(stream?.readyState === EventSource.OPEN), 2500);
    } finally { button.disabled = false; }
  });

  $('#heading-room').textContent = room;
  $('#room-label').textContent = room;
  loadHistory().catch(() => setStatus(false));
  connect();
})();
