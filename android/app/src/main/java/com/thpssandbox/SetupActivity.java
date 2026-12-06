package com.thpssandbox;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Arrays;

/**
 * Clean-room Android setup screen: lets the user pick their own PS1 disc image (.bin / .img / .iso / .cue),
 * packs it locally into a .thpkg package via the Rust thps_pack_disc FFI, and launches ThpsGameActivity.
 */
public class SetupActivity extends Activity {
    private static final int REQ_PICK_DISC = 1001;

    static {
        System.loadLibrary("SDL3");
        System.loadLibrary("main");
    }

    private static native String nativePackDisc(String discPath, String outDir);

    private TextView statusView;
    private Button pickButton;
    private LinearLayout pkgListLayout;
    private boolean busy = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(12, 18, 30));
        int pad = dp(20);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("THPS Sandbox");
        title.setTextColor(Color.WHITE);
        title.setTextSize(26f);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("1. Select your own PS1 .bin / .img / .iso disc image.\n"
                + "2. Build the local .thpkg package on-device.\n"
                + "3. Tap Play (connect a Bluetooth/USB gamepad; 2nd pad splits screen!).");
        sub.setTextColor(Color.rgb(190, 205, 225));
        sub.setTextSize(14f);
        sub.setPadding(0, dp(8), 0, dp(16));
        root.addView(sub);

        pickButton = new Button(this);
        pickButton.setText("Select .bin / .img / .iso Disc & Build");
        pickButton.setOnClickListener(v -> openDiscPicker());
        root.addView(pickButton);

        statusView = new TextView(this);
        statusView.setTextColor(Color.rgb(160, 230, 180));
        statusView.setTextSize(14f);
        statusView.setPadding(0, dp(12), 0, dp(12));
        root.addView(statusView);

        TextView builtHdr = new TextView(this);
        builtHdr.setText("Built Packages:");
        builtHdr.setTextColor(Color.WHITE);
        builtHdr.setTextSize(16f);
        builtHdr.setPadding(0, dp(8), 0, dp(8));
        root.addView(builtHdr);

        pkgListLayout = new LinearLayout(this);
        pkgListLayout.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(pkgListLayout);
        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        setContentView(root);
        refreshPackages();
    }

    private File packageDir() {
        File dir = new File(getFilesDir(), "packages");
        if (!dir.exists()) {
            //noinspection ResultOfMethodCallIgnored
            dir.mkdirs();
        }
        return dir;
    }

    private void refreshPackages() {
        pkgListLayout.removeAllViews();
        File[] files = packageDir().listFiles((d, name) -> name.toLowerCase().endsWith(".thpkg"));
        if (files == null || files.length == 0) {
            TextView empty = new TextView(this);
            empty.setText("No .thpkg built yet. Tap the button above to select your .bin disc.");
            empty.setTextColor(Color.rgb(145, 160, 180));
            pkgListLayout.addView(empty);
            return;
        }
        Arrays.sort(files, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));
        for (File pkg : files) {
            Button playBtn = new Button(this);
            double mb = pkg.length() / (1024.0 * 1024.0);
            playBtn.setText(String.format("Play  %s  (%.1f MB)", pkg.getName(), mb));
            playBtn.setGravity(Gravity.CENTER);
            playBtn.setOnClickListener(v -> launchPackage(pkg));
            pkgListLayout.addView(playBtn);
        }
    }

    private void launchPackage(File pkg) {
        Intent intent = new Intent(this, ThpsGameActivity.class);
        intent.putExtra(ThpsGameActivity.EXTRA_PKG_PATH, pkg.getAbsolutePath());
        File thps1 = new File(packageDir(), "thps1.thpkg");
        if (!pkg.getName().equalsIgnoreCase("thps1.thpkg") && thps1.isFile()) {
            intent.putExtra(ThpsGameActivity.EXTRA_TABLES_PATH, thps1.getAbsolutePath());
        }
        startActivity(intent);
    }

    private void openDiscPicker() {
        if (busy) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQ_PICK_DISC);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_PICK_DISC && resultCode == RESULT_OK && data != null && data.getData() != null) {
            buildFromUri(data.getData());
        }
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null && !n.isEmpty()) return n;
            }
        } catch (Exception ignored) {
        }
        return "disc.bin";
    }

    private void buildFromUri(Uri uri) {
        busy = true;
        pickButton.setEnabled(false);
        String name = queryDisplayName(uri);
        statusView.setTextColor(Color.rgb(240, 220, 120));
        statusView.setText("Copying " + name + "...");

        new Thread(() -> {
            File tmp = new File(getCacheDir(), "import_" + name.replaceAll("[^A-Za-z0-9._-]", "_"));
            try {
                try (InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    if (in == null) throw new Exception("cannot open selected file");
                    byte[] buf = new byte[256 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                    }
                }
                runOnUiThread(() -> statusView.setText("Building .thpkg from " + name + " (this takes ~10-30s)..."));
                String res = nativePackDisc(tmp.getAbsolutePath(), packageDir().getAbsolutePath());
                runOnUiThread(() -> {
                    busy = false;
                    pickButton.setEnabled(true);
                    if (res != null && res.startsWith("OK:")) {
                        statusView.setTextColor(Color.rgb(130, 235, 160));
                        statusView.setText("Built: " + new File(res.substring(3)).getName());
                        refreshPackages();
                    } else {
                        statusView.setTextColor(Color.rgb(255, 130, 130));
                        statusView.setText("Build failed: " + (res != null ? res : "unknown error"));
                    }
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    busy = false;
                    pickButton.setEnabled(true);
                    statusView.setTextColor(Color.rgb(255, 130, 130));
                    statusView.setText("Error: " + e.getMessage());
                });
            } finally {
                if (tmp.exists()) {
                    //noinspection ResultOfMethodCallIgnored
                    tmp.delete();
                }
            }
        }).start();
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
