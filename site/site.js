// Scripts that every Caliper page shares.

customElements.whenDefined('sternbild-product-header').then(() => {
  // The shared header exposes no CSS parts for its row or navigation. Keep the desktop labels at
  // 17 px and vary the space between them from the menu breakpoint (900 px) to desktop (1120 px).
  // The menu's 12 px gap and 16 px inset leave room for both player buttons at 901 px.
  const landingHeader = document.querySelector('sternbild-product-header.cal-head')?.shadowRoot;
  if (landingHeader) {
    const style = document.createElement('style');
    style.textContent = `
      @media (900px < width <= 1120px) {
        .wrap {
          --header-step: calc((100vw - 900px) / (1120 - 900));
          padding-inline: calc(16px + 16 * var(--header-step));
          gap: calc(12px + 32 * var(--header-step));
        }
        .nav { gap: calc(12px + 16 * var(--header-step)); font-size: 17px; }
        ::slotted([data-style]) { padding-inline: calc(10px + 4 * var(--header-step)); }
      }`;
    landingHeader.append(style);
  }

  // The catalog pages zoom the product header above 1440 px. The header places an open menu panel
  // at its button with screen pixels from getBoundingClientRect, but inside the zoomed header a pixel offset is
  // zoomed again. This converts the panel's offset and height limit back into the header's own pixels.
  const proto = customElements.get('sternbild-product-header').prototype;
  const place = proto._positionPanel;
  if (typeof place !== 'function') return;
  proto._positionPanel = function positionPanel(index) {
    place.call(this, index);
    const zoom = this.currentCSSZoom || 1;
    const panel = this.groups && this.groups[index] && this.groups[index].panel;
    if (!panel || Math.abs(zoom - 1) < 0.001) return;
    const left = parseFloat(panel.style.left);
    if (Number.isFinite(left)) panel.style.left = `${Math.round(left / zoom)}px`;
    const maxHeight = parseFloat(panel.style.maxHeight);
    if (Number.isFinite(maxHeight)) panel.style.maxHeight = `${Math.floor(maxHeight / zoom)}px`;
  };
});

// Copy buttons beside install commands on the home and offerings pages.
function bindCopyButtons() {
  document.querySelectorAll('[data-copy]').forEach((button) => {
    if (button.dataset.copyBound) return;
    button.dataset.copyBound = '1';
    const label = button.textContent;
    let timer = 0;
    button.addEventListener('click', async () => {
      const code = button.parentElement && button.parentElement.querySelector('code');
      if (!code) return;
      try {
        await navigator.clipboard.writeText(code.textContent.trim());
        button.textContent = 'Copied';
      } catch {
        const range = document.createRange();
        range.selectNodeContents(code);
        const sel = getSelection();
        if (sel) {
          sel.removeAllRanges();
          sel.addRange(range);
        }
        button.textContent = 'Selected';
      }
      clearTimeout(timer);
      timer = setTimeout(() => { button.textContent = label; }, 1600);
    });
  });
}

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', bindCopyButtons, { once: true });
} else {
  bindCopyButtons();
}
