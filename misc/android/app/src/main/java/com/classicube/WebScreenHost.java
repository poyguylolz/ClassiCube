package com.classicube;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ConcurrentLinkedQueue;
import org.json.JSONObject;
import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.WindowManager;
import android.webkit.JsPromptResult;
import android.webkit.JsResult;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

// Draws web pages for the in-world screens using Android's own WebView (Android 4.4 and newer)
// Each page lives on its own private virtual display, and what it draws is read back with an ImageReader
// Messages have the same layout as the computer link (see src/WebScreens.h)
final class WebScreenHost {
	private final Activity activity;
	private final Handler ui = new Handler(Looper.getMainLooper());
	private final Handler frameHandler;
	private final HandlerThread frameThread;
	private final ConcurrentHashMap<Integer, Page> pages = new ConcurrentHashMap<Integer, Page>();
	private final ConcurrentLinkedQueue<byte[]> events = new ConcurrentLinkedQueue<byte[]>();
	private volatile int maxWidth = 640, maxHeight = 360, fps = 15;
	private boolean ticking;

	WebScreenHost(Activity activity) {
		this.activity = activity;
		frameThread = new HandlerThread("ccweb-frames");
		frameThread.start();
		frameHandler = new Handler(frameThread.getLooper());
	}

	// called on the game thread
	void message(final int type, final byte[] data) {
		ui.post(new Runnable() {
			public void run() {
				try {
					handle(type, ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN));
				} catch (Exception e) {
					Log.w("CC_WEB", "web screen failed", e);
				}
			}
		});
	}

	// called on the game thread: writes one title/finished event or one picture into dst
	int poll(ByteBuffer dst) {
		dst.clear();
		byte[] event = events.poll();
		if (event != null) {
			dst.put(event);
			return event.length;
		}
		for (Page page : pages.values()) {
			int length = page.read(dst);
			if (length > 0) return length;
		}
		return 0;
	}

	// video position, so it can be passed on to other players
	private void addTime(int id, float seconds) {
		ByteBuffer buf = ByteBuffer.allocate(9).order(ByteOrder.LITTLE_ENDIAN);
		buf.put((byte)'p').putInt(id).putFloat(seconds);
		if (events.size() < 64) events.add(buf.array());
	}

	private void addEvent(char type, int id, String text) {
		byte[] utf8;
		try {
			utf8 = text.getBytes("UTF-8");
		} catch (java.io.UnsupportedEncodingException e) {
			return;
		}
		int length = Math.min(utf8.length, 60);
		ByteBuffer buf = ByteBuffer.allocate(5 + length).order(ByteOrder.LITTLE_ENDIAN);
		buf.put((byte)type).putInt(id).put(utf8, 0, length);
		if (events.size() < 64) events.add(buf.array());
	}

	private static String readText(ByteBuffer data) throws java.io.UnsupportedEncodingException {
		return new String(data.array(), data.position(), data.remaining(), "UTF-8");
	}

	private void handle(int type, ByteBuffer data) throws Exception {
		if (type == 'H') {
			data.get(); // protocol version
			maxWidth  = data.getShort() & 0xFFFF;
			maxHeight = data.getShort() & 0xFFFF;
			fps       = Math.max(1, data.get() & 0xFF);
			return;
		}
		int id = data.getInt();
		Page page = pages.get(id);
		if (type == 'C') {
			if (page != null) return;
			int width = data.getShort() & 0xFFFF, height = data.getShort() & 0xFFFF;
			page = new Page(id);
			page.open(width, height);
			page.navigate(readText(data));
			pages.put(id, page);
			startTicking();
			return;
		}
		if (page == null) return;

		switch (type) {
		case 'N': page.navigate(readText(data)); break;
		case 'X': pages.remove(id); page.close(); break;
		case 'S': page.resize(data.getShort() & 0xFFFF, data.getShort() & 0xFFFF); break;
		case 'K': page.click(data.getShort() & 0xFFFF, data.getShort() & 0xFFFF); break;
		case 'T': page.type(readText(data)); break;
		case 'E': page.pressEnter(); break;
		case 'R': page.web.reload(); break;
		case 'M': page.setMedia(data.get(), data.getFloat()); break;
		case 'Q': page.web.invalidate(); break;
		}
	}

	// keeps volume etc applied as pages change, and notices when videos finish
	private void startTicking() {
		if (ticking) return;
		ticking = true;
		ui.postDelayed(new Runnable() {
			public void run() {
				for (Page page : pages.values()) page.applyMedia();
				if (pages.isEmpty()) ticking = false;
				else ui.postDelayed(this, 1000);
			}
		}, 1000);
	}

	// app went to the background: nothing should keep playing
	void pause() {
		ui.post(new Runnable() {
			public void run() {
				for (Page page : pages.values()) {
					page.media("if(!m.paused){m.setAttribute('data-cc-resume','1');m.pause();}");
					page.web.onPause();
				}
			}
		});
	}

	void resume() {
		ui.post(new Runnable() {
			public void run() {
				for (Page page : pages.values()) {
					page.web.onResume();
					page.media("if(m.getAttribute('data-cc-resume')){m.removeAttribute('data-cc-resume');m.play();}");
				}
			}
		});
	}

	void destroy() {
		for (Page page : pages.values()) page.close();
		pages.clear();
		frameThread.quit();
	}

	private static boolean isWebUrl(String url) {
		String lower = url.toLowerCase(java.util.Locale.US);
		return lower.startsWith("http://") || lower.startsWith("https://");
	}

	private final class Page {
		final int id;
		WebView web;
		private Presentation window;
		private VirtualDisplay display;
		private ImageReader reader;
		private Image latest; // newest picture not yet given to the game
		private boolean closed, ended, looping, paused;
		private float volume = -1, speed = -1, seek = -1;
		private int pageWidth, pageHeight, width, height;
		private long lastFrame;
		private String url = "";

		Page(int id) { this.id = id; }

		// pageWidth/Height is the size the web page sees, the picture may be smaller
		void open(int wantedWidth, int wantedHeight) {
			pageWidth  = Math.min(Math.max(wantedWidth,  64), 1920);
			pageHeight = Math.min(Math.max(wantedHeight, 64), 1080);
			float scale = Math.min(1.0f, Math.min((float)maxWidth / pageWidth, (float)maxHeight / pageHeight));
			width  = Math.max(64, Math.round(pageWidth  * scale));
			height = Math.max(64, Math.round(pageHeight * scale));
			// a lower density makes the page lay out as if it were pageWidth wide
			int density = Math.max(1, Math.round(160.0f * width / pageWidth));

			synchronized (this) {
				closed = false;
				reader = ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 4);
			}
			reader.setOnImageAvailableListener(new ImageReader.OnImageAvailableListener() {
				public void onImageAvailable(ImageReader source) { takeImage(source); }
			}, frameHandler);

			DisplayManager manager = (DisplayManager)activity.getSystemService(Context.DISPLAY_SERVICE);
			display = manager.createVirtualDisplay("ccweb" + id, width, height, density, reader.getSurface(),
					DisplayManager.VIRTUAL_DISPLAY_FLAG_PRESENTATION);
			window = new Presentation(activity, display.getDisplay());
			// must never steal keyboard focus from the game
			window.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);

			web = new WebView(window.getContext());
			WebSettings settings = web.getSettings();
			settings.setJavaScriptEnabled(true);
			settings.setDomStorageEnabled(true);
			settings.setMediaPlaybackRequiresUserGesture(false);
			// links can come from other players, so keep pages away from anything on the phone
			settings.setAllowFileAccess(false);
			settings.setAllowContentAccess(false);
			settings.setGeolocationEnabled(false);

			web.setWebViewClient(new WebViewClient() {
				@Override
				public boolean shouldOverrideUrlLoading(WebView view, String target) {
					return !isWebUrl(target); // blocks intent:, market:, file: etc
				}

				@Override
				public void onPageFinished(WebView view, String target) {
					ended = false;
					applyMedia();
				}
			});
			web.setWebChromeClient(new WebChromeClient() {
				@Override
				public void onReceivedTitle(WebView view, String title) {
					if (title != null) addEvent('t', id, title);
				}

				// pop up boxes would cover the game
				@Override
				public boolean onJsAlert(WebView view, String target, String message, JsResult result) {
					result.cancel();
					return true;
				}

				@Override
				public boolean onJsConfirm(WebView view, String target, String message, JsResult result) {
					result.cancel();
					return true;
				}

				@Override
				public boolean onJsPrompt(WebView view, String target, String message, String value, JsPromptResult result) {
					result.cancel();
					return true;
				}
			});

			window.setContentView(web);
			window.show();
		}

		private synchronized void takeImage(ImageReader source) {
			if (closed || source != reader) return;
			Image image = source.acquireLatestImage();
			if (image == null) return;
			if (latest != null) latest.close();
			latest = image;
		}

		synchronized int read(ByteBuffer dst) {
			long now = SystemClock.uptimeMillis();
			if (closed || latest == null || now - lastFrame < 1000 / fps) return 0;
			int length = 9 + width * height * 4;
			if (length > dst.capacity()) return 0;

			Image.Plane plane = latest.getPlanes()[0];
			ByteBuffer pixels = plane.getBuffer();
			int stride = plane.getRowStride(); // rows may have padding after them
			dst.order(ByteOrder.LITTLE_ENDIAN);
			dst.put((byte)'F').putInt(id).putShort((short)width).putShort((short)height);
			for (int y = 0; y < height; y++) {
				pixels.limit(y * stride + width * 4);
				pixels.position(y * stride);
				dst.put(pixels);
			}
			latest.close();
			latest = null;
			lastFrame = now;
			return length;
		}

		void navigate(String target) {
			if (!isWebUrl(target)) return;
			url = target;
			ended = false;
			seek = -1;
			web.loadUrl(target);
		}

		void resize(int wantedWidth, int wantedHeight) {
			close();
			open(wantedWidth, wantedHeight);
			if (url.length() > 0) web.loadUrl(url);
		}

		void click(int x, int y) {
			final float px = (float)x * width / pageWidth, py = (float)y * height / pageHeight;
			final long start = SystemClock.uptimeMillis();
			touch(MotionEvent.ACTION_DOWN, start, start, px, py);
			ui.postDelayed(new Runnable() {
				public void run() {
					if (!closed) touch(MotionEvent.ACTION_UP, start, SystemClock.uptimeMillis(), px, py);
				}
			}, 60);
		}

		private void touch(int action, long start, long now, float x, float y) {
			MotionEvent event = MotionEvent.obtain(start, now, action, x, y, 0);
			event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
			web.dispatchTouchEvent(event);
			event.recycle();
		}

		// types into whatever was last clicked
		void type(String text) {
			web.evaluateJavascript("document.execCommand('insertText',false," + JSONObject.quote(text) + ")", null);
		}

		void pressEnter() {
			web.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ENTER));
			web.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP,   KeyEvent.KEYCODE_ENTER));
		}

		void media(String code) {
			web.evaluateJavascript("document.querySelectorAll('video,audio').forEach(function(m){" + code + "})", null);
		}

		void setMedia(int op, float value) {
			if (Float.isNaN(value) || Math.abs(value) > 1e7f) return;
			switch (op) {
			case 0: volume = Math.min(Math.max(value, 0), 1); media("m.volume=" + volume); break;
			case 1: paused = true;  media("m.pause()"); break;
			case 2: paused = false; media("m.play()");  break;
			case 3: seek = Math.max(value, 0); applyMedia(); break; // once the video has loaded
			case 4: speed = Math.min(Math.max(value, 0.1f), 4); media("m.playbackRate=" + speed); break;
			case 5: looping = value != 0; break;
			}
		}

		void applyMedia() {
			if (closed) return;
			final float wanted = seek;
			String code = "(function(){var e=false,p=-1,k=false;document.querySelectorAll('video,audio').forEach(function(m){"
					+ "var d=m.duration;"
					+ (wanted >= 0
						? "if(m.readyState>0){if(isFinite(d))m.currentTime=" + (looping ? "d>0?" + wanted + "%d:0" : "Math.min(" + wanted + ",d)") + ";k=true;}"
						: "if(p<0&&isFinite(d)&&m.currentTime>0)p=m.currentTime;")
					+ (volume >= 0 ? "m.volume=" + volume + ";" : "")
					+ (speed  >= 0 ? "m.playbackRate=" + speed + ";" : "")
					+ (looping ? "m.loop=true;" : "")
					+ (paused  ? "m.pause();"   : "")
					+ "if(m.ended&&m.duration>30)e=true;});return [e,p,k];})()";
			web.evaluateJavascript(code, new ValueCallback<String>() {
				public void onReceiveValue(String result) {
					// looks like [false,12.5,false]
					String[] parts = result == null ? new String[0] : result.replace("[", "").replace("]", "").split(",");
					if (parts.length != 3) return;
					boolean done = "true".equals(parts[0]);
					if ("true".equals(parts[2])) {
						if (seek == wanted) seek = -1;
					} else if (wanted < 0 && seek < 0) {
						try {
							float time = Float.parseFloat(parts[1]);
							if (time >= 0) addTime(id, time);
						} catch (NumberFormatException e) {
							Log.w("CC_WEB", "bad time", e);
						}
					}
					if (done && !ended) addEvent('d', id, "");
					ended = done;
				}
			});
		}

		void close() {
			synchronized (this) {
				closed = true;
				if (latest != null) latest.close();
				latest = null;
			}
			window.dismiss();
			web.destroy();
			display.release();
			reader.close();
		}
	}
}
