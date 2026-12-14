package dev.chupa;

import android.app.Activity;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Bundle;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.io.ByteArrayInputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * Minimal Android host for Chupa. The native side attaches this Activity and
 * its WebView, runs the generated app entry, and serves chupa:// assets.
 */
public class ChupaActivity extends Activity {
  private static final String BRIDGE_NAME = "__chupaAndroid";

  static {
    System.loadLibrary("chupa_app");
  }

  private WebView webView;
  private String shimScript = "";

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);

    WebView.setWebContentsDebuggingEnabled(
        (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0);

    webView = new WebView(this);
    WebSettings settings = webView.getSettings();
    settings.setJavaScriptEnabled(true);
    settings.setDomStorageEnabled(true);
    settings.setAllowFileAccess(false);
    settings.setAllowContentAccess(false);
    webView.addJavascriptInterface(new ChupaBridge(), BRIDGE_NAME);
    webView.setWebViewClient(new ChupaClient());
    setContentView(webView);

    nativeInit(this, webView);
  }

  @Override
  protected void onDestroy() {
    nativeDestroy();
    if (webView != null) {
      webView.removeJavascriptInterface(BRIDGE_NAME);
      webView.destroy();
      webView = null;
    }
    super.onDestroy();
  }

  @Override
  @SuppressWarnings("deprecation")
  public void onBackPressed() {
    if (webView != null && webView.canGoBack()) {
      webView.goBack();
    } else {
      super.onBackPressed();
    }
  }

  // Called by nativeInit before the app entry navigates.
  public void chupaSetShim(String script) {
    shimScript = script == null ? "" : script;
  }

  public void chupaLoadHtml(String html) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.loadDataWithBaseURL(
            "chupa://app/", injectShim(html), "text/html", "UTF-8", null);
      }
    });
  }

  public void chupaNavigate(String url) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.loadUrl(url);
      }
    });
  }

  public void chupaEval(String script) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.evaluateJavascript(script, null);
      }
    });
  }

  public void chupaSetTitle(String title) {
    runOnUiThread(() -> setTitle(title));
  }

  public void chupaOpenDevTools(boolean enabled) {
    runOnUiThread(() -> WebView.setWebContentsDebuggingEnabled(enabled));
  }

  public void chupaShow() {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.onResume();
      }
    });
  }

  public void chupaClose() {
    runOnUiThread(this::finish);
  }

  private String injectShim(String html) {
    if (html == null) {
      return "";
    }
    if (shimScript == null || shimScript.isEmpty()) {
      return html;
    }
    String tag = "<script>" + shimScript + "</script>";
    int head = html.indexOf("<head");
    if (head >= 0) {
      int end = html.indexOf('>', head);
      if (end >= 0) {
        return html.substring(0, end + 1) + tag + html.substring(end + 1);
      }
    }
    int htmlTag = html.indexOf("<html");
    if (htmlTag >= 0) {
      int end = html.indexOf('>', htmlTag);
      if (end >= 0) {
        return html.substring(0, end + 1) + tag + html.substring(end + 1);
      }
    }
    return tag + html;
  }

  private WebResourceResponse notFound() {
    return new WebResourceResponse(
        "text/plain",
        "utf-8",
        404,
        "Not Found",
        Collections.emptyMap(),
        new ByteArrayInputStream(new byte[0]));
  }

  private final class ChupaClient extends WebViewClient {
    @Override
    public void onPageStarted(WebView view, String url, Bitmap favicon) {
      super.onPageStarted(view, url, favicon);
      if (shimScript != null && !shimScript.isEmpty()) {
        view.evaluateJavascript(shimScript, null);
      }
    }

    @Override
    public WebResourceResponse shouldInterceptRequest(WebView view,
                                                      WebResourceRequest request) {
      if (request == null || request.getUrl() == null) {
        return null;
      }
      Uri uri = request.getUrl();
      if (!"chupa".equals(uri.getScheme())) {
        return null;
      }
      try {
        Object[] resolved = nativeResolveAsset(uri.toString());
        if (resolved == null || resolved.length < 2) {
          return notFound();
        }
        String mime = resolved[0] instanceof String
            ? (String) resolved[0]
            : "application/octet-stream";
        byte[] data = resolved[1] instanceof byte[] ? (byte[]) resolved[1] : new byte[0];
        if (mime.startsWith("text/html")) {
          data = injectShim(new String(data, StandardCharsets.UTF_8))
                     .getBytes(StandardCharsets.UTF_8);
        }
        Map<String, String> headers = new HashMap<>();
        headers.put("Access-Control-Allow-Origin", "*");
        return new WebResourceResponse(
            mime, "utf-8", 200, "OK", headers, new ByteArrayInputStream(data));
      } catch (RuntimeException error) {
        return notFound();
      }
    }
  }

  private final class ChupaBridge {
    @JavascriptInterface
    public void postMessage(String message) {
      nativeOnMessage(message, currentOrigin());
    }
  }

  private String currentOrigin() {
    String url = webView != null ? webView.getUrl() : null;
    return url != null ? url : "about:blank";
  }

  private native void nativeInit(Activity activity, WebView webView);

  private native void nativeOnMessage(String message, String origin);

  private native Object[] nativeResolveAsset(String url);

  private native void nativeDestroy();
}
