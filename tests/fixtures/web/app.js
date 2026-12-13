import { moduleValue } from "chupa://app/module.js";

(async () => {
  const results = {};

  try {
    results.protocol = location.protocol;
    results.host = location.host;
    results.href = location.href;

    const app = document.getElementById("app");
    const style = getComputedStyle(app);
    results.color = style.color;
    results.background = style.backgroundColor;

    const dataResponse = await fetch("chupa://app/data.json");
    results.dataOk = dataResponse.ok;
    results.dataContentType = dataResponse.headers.get("content-type") || "";
    const data = await dataResponse.json();
    results.dataGreeting = data.greeting;
    results.dataValue = data.value;

    const rootResponse = await fetch("chupa://app/?cache=1#fragment");
    results.rootOk = rootResponse.ok;
    results.rootContentType = rootResponse.headers.get("content-type") || "";
    const rootText = await rootResponse.text();
    results.rootHasApp = rootText.includes('id="app"');

    const manualResponse = await fetch("chupa://app/manual.txt");
    results.manualOk = manualResponse.ok;
    results.manualContentType = manualResponse.headers.get("content-type") || "";
    results.manual = await manualResponse.text();

    results.moduleValue = moduleValue;
    results.add = await window.chupa.invoke("add", [20, 22]);

    try {
      const missing = await fetch("chupa://app/missing.txt");
      results.missing = "status:" + missing.status;
    } catch (error) {
      results.missing = "error:" + String(error);
    }
  } catch (error) {
    results.fatal = String(error && error.stack ? error.stack : error);
  }

  try {
    await window.chupa.invoke("report", [results]);
  } catch (error) {
    console.error("report failed", error);
  }
})();
