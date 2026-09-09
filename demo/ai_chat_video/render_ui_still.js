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
      throw new Error("Set CODEX_NODE_MODULES to the folder containing playwright-core.");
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
  const outputPath = path.join(outputDir, "aura_ai_chat_ui_complete.png");
  fs.mkdirSync(outputDir, { recursive: true });

  const browser = await chromium.launch({
    executablePath: findEdge(),
    headless: true
  });

  try {
    const page = await browser.newPage({
      viewport: { width: 736, height: 896 },
      deviceScaleFactor: 1
    });
    await page.goto(pathToFileURL(path.join(root, "index.html")).href, {
      waitUntil: "load"
    });
    await page.waitForFunction(() => window.__demoReady || window.__renderError, null, {
      timeout: 30_000
    });
    const startupError = await page.evaluate(() => window.__renderError || null);
    if (startupError) throw new Error(startupError);

    const dataUrl = await page.evaluate(() => window.renderUiPng(5600));
    const base64 = dataUrl.replace(/^data:image\/png;base64,/, "");
    fs.writeFileSync(outputPath, Buffer.from(base64, "base64"));
    console.log(outputPath);
  } finally {
    await browser.close();
  }
}

main().catch(error => {
  console.error(error && error.stack || error);
  process.exitCode = 1;
});
