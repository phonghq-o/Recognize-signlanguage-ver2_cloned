"use strict";

const fs = require("fs");
const path = require("path");
const { pathToFileURL } = require("url");

function loadPlaywright() {
  try {
    return require("playwright-core");
  } catch (_error) {
    const bundled = process.env.CODEX_NODE_MODULES;
    if (!bundled) {
      throw new Error(
        "playwright-core was not found. Set NODE_PATH or CODEX_NODE_MODULES " +
        "to the folder containing playwright-core."
      );
    }
    return require(path.join(bundled, "playwright-core"));
  }
}

function findEdge() {
  const candidates = [
    process.env.EDGE_PATH,
    "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
    "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe"
  ].filter(Boolean);
  const edge = candidates.find(candidate => fs.existsSync(candidate));
  if (!edge) throw new Error("Microsoft Edge was not found. Set EDGE_PATH.");
  return edge;
}

async function main() {
  const { chromium } = loadPlaywright();
  const root = __dirname;
  const outputDir = path.join(root, "output");
  fs.mkdirSync(outputDir, { recursive: true });
  const posterPath = path.join(outputDir, "aura_ai_chat_demo_poster.png");
  const defaultVideoPath = path.join(outputDir, "aura_ai_chat_demo.mp4");

  const browser = await chromium.launch({
    executablePath: findEdge(),
    headless: true,
    args: [
      "--autoplay-policy=no-user-gesture-required",
      "--disable-background-timer-throttling",
      "--disable-renderer-backgrounding"
    ]
  });

  try {
    const page = await browser.newPage({
      viewport: { width: 1920, height: 1080 },
      deviceScaleFactor: 1,
      acceptDownloads: true
    });
    page.on("console", message => {
      if (message.type() === "error") console.error("browser:", message.text());
    });
    await page.goto(pathToFileURL(path.join(root, "index.html")).href, {
      waitUntil: "load"
    });
    await page.waitForFunction(() => window.__demoReady || window.__renderError, null, {
      timeout: 30_000
    });
    const startupError = await page.evaluate(() => window.__renderError || null);
    if (startupError) throw new Error(startupError);

    await page.evaluate(() => window.renderAtForPoster(5600));
    await page.screenshot({ path: posterPath, type: "png" });

    const downloadPromise = page.waitForEvent("download", { timeout: 20_000 });
    const resultPromise = page.evaluate(() => window.startRender());
    const download = await downloadPromise;
    const result = await resultPromise;
    const videoPath = result.extension === "mp4"
      ? defaultVideoPath
      : path.join(outputDir, `aura_ai_chat_demo.${result.extension}`);
    await download.saveAs(videoPath);
    await page.waitForFunction(() => window.__renderDone, null, { timeout: 15_000 });

    const stat = fs.statSync(videoPath);
    console.log(JSON.stringify({
      video: videoPath,
      poster: posterPath,
      mimeType: result.mimeType,
      bytes: stat.size
    }, null, 2));
  } finally {
    await browser.close();
  }
}

main().catch(error => {
  console.error(error && error.stack || error);
  process.exitCode = 1;
});
