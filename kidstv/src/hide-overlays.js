// Injected into YouTube's player frame. Fails closed: every element in the
// frame is made invisible, then only the video and its captions are shown
// again. Anything YouTube adds or renames (related videos, recommendations,
// end screens, cards, title bar, logo) therefore stays hidden by default.
// kidstv --dev --play ID --check-end DIR counts anything else still visible.
(function () {
    if (location.hostname !== "www.youtube-nocookie.com") return;

    const css = `
      body * { visibility: hidden !important; pointer-events: none !important; }
      video.video-stream,
      .ytp-caption-window-container, .ytp-caption-window-container * {
        visibility: visible !important;
      }`;

    function add() {
        if (document.getElementById("kidstv-hide")) return;
        const style = document.createElement("style");
        style.id = "kidstv-hide";
        style.textContent = css;
        (document.head || document.documentElement).appendChild(style);
    }

    // The document may not have an element yet this early; add the style as
    // soon as it does, and put it back if the player ever removes it.
    new MutationObserver(add).observe(document, { childList: true, subtree: true });
    if (document.documentElement) add();
})();
