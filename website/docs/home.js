// The theme switch changes only the screenshot and its full-size links.
const mixer = document.querySelector('#mixer');
const themes = document.querySelector('.toggle');
themes.hidden = false;
for (const button of themes.querySelectorAll('button')) {
  button.addEventListener('click', () => {
    const image = button.dataset.theme === 'light' ? 'openmix-desk-light' : 'openmix-desk';
    const path = 'assets/' + image + '.png';
    mixer.src = path;
    mixer.parentElement.href = path;
    document.querySelector('#full').href = path;
    for (const option of themes.querySelectorAll('button')) {
      option.setAttribute('aria-pressed', String(option === button));
    }
  });
}

// Enhance the static routing table without connecting to the audio engine.
const matrix = document.querySelector('.routing-demo table');
const reset = document.querySelector('#reset');
const status = document.querySelector('#example');
const hint = status.textContent;
const sources = [...matrix.tBodies[0].rows];
const destinations = matrix.tHead.rows[0].cells;
const sends = [];
function describe(column) {
  const active = sources.filter(row => row.cells[column].querySelector('button').getAttribute('aria-pressed') === 'true');
  const names = active.map(row => row.cells[0].textContent);
  status.textContent = destinations[column].textContent + ' receives ' + (names.join(', ') || 'no sources') + '.';
  if (column === 3 && names.includes('Discord')) {
    status.textContent += ' Sending Discord back to the call can cause an echo.';
  }
}
for (const row of sources) {
  for (const cell of [...row.cells].slice(1)) {
    const button = document.createElement('button');
    const initial = cell.textContent === 'On';
    button.setAttribute('aria-label', row.cells[0].textContent + ' to ' + destinations[cell.cellIndex].textContent);
    button.setAttribute('aria-pressed', String(initial));
    button.innerHTML = '<svg aria-hidden="true"><use href="#check"/></svg>';
    button.addEventListener('click', () => {
      button.setAttribute('aria-pressed', String(button.getAttribute('aria-pressed') !== 'true'));
      describe(cell.cellIndex);
    });
    sends.push({button, initial});
    cell.replaceChildren(button);
  }
}
status.setAttribute('role', 'status');
reset.hidden = false;
reset.addEventListener('click', () => {
  for (const {button, initial} of sends) button.setAttribute('aria-pressed', String(initial));
  status.textContent = hint;
});

const panel = document.querySelector('.tour-panel');
const preview = panel.querySelector('img');
for (const topic of document.querySelectorAll('.topics details')) {
  topic.addEventListener('toggle', () => {
    if (!topic.open) return;
    const path = 'assets/' + topic.dataset.image + '.png';
    preview.src = path;
    preview.alt = topic.dataset.alt;
    panel.href = path;
  });
}
