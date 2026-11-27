// Injected into YouTube's player frame. Hides everything the player draws on
// top of the video that could show other videos: the related-videos button
// and its thumbnails, the recommendations panel, end-screen tiles, cards, the
// title bar and channel button, and the pause overlay. Found by probing the
// live player (kidstv --dev --play ID --check-end DIR); YouTube renames these
// from time to time, so the broad [class*=...] rules catch new names too.
(function () {
    if (location.hostname !== "www.youtube-nocookie.com") return;

    // ytm-custom-control is the player's whole control layer (title, channel
    // icon, YouTube logo, play/pause symbol, related-videos button). It is
    // drawn even with controls off; Kids TV draws its own controls instead.
    // Captions are a separate layer and stay.
    const css = `
      ytm-custom-control, .ytmCustomControlHost, .ytmWatchPlayerControlsHost,
      .ytmFullscreenRelatedVideosEntryPointViewModelHost,
      .ytFullscreenVideoRecommendationsHost,
      .ytmSlimMetadataButtonRendererHost,
      [class*="RelatedVideos"], [class*="VideoRecommendations"],
      [class*="Endscreen"], [class*="endscreen"],
      .ytp-ce-element, .ytp-endscreen-content, .ytp-pause-overlay,
      .ytp-cards-teaser, .ytp-cards-button, .ytp-chrome-top,
      .ytp-watermark, .ytp-youtube-button {
        display: none !important;
        visibility: hidden !important;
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
