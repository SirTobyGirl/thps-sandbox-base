package com.thpssandbox;

import org.libsdl.app.SDLActivity;

import java.util.ArrayList;
import java.util.List;

/**
 * SDL3 native game activity: boots libmain.so directly into the Boot Game Mode Selector with the
 * local .thpkg package built from the user's .bin disc image.
 */
public class ThpsGameActivity extends SDLActivity {
    public static final String EXTRA_PKG_PATH = "pkg_path";
    public static final String EXTRA_TABLES_PATH = "tables_path";

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override
    protected String[] getArguments() {
        List<String> args = new ArrayList<>();
        String pkg = getIntent() != null ? getIntent().getStringExtra(EXTRA_PKG_PATH) : null;
        if (pkg != null && !pkg.isEmpty()) {
            args.add(pkg);
            args.add("--skate");
            String tables = getIntent().getStringExtra(EXTRA_TABLES_PATH);
            if (tables != null && !tables.isEmpty()) {
                args.add("--tables");
                args.add(tables);
            }
        }
        return args.toArray(new String[0]);
    }
}
