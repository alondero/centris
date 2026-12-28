package org.centris;

import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.net.Uri;
import android.os.Process;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Log;
import android.widget.EditText;
import android.widget.FrameLayout;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.CountDownLatch;

public class CentrisActivity extends SDLActivity {
    private static final String TAG = "centris";
    private static final String KEPT_COPY = "original.copy";
    private static final String RECIPE = "original.recipe";
    private static final String NOTHING_PICKED = "nothing:";
    private static final int PICK_ORIGINAL = 0x4F52;
    private static final String ARGUMENTS_EXTRA = "args";
    private static final String PARENT_FOLDER = "..";
    private static final int FIELD_MARGIN_DP = 20, EXIT_GRACE_MS = 1000;

    private static final class Choice {
        final CountDownLatch made = new CountDownLatch(1);
        volatile String path;

        void make(String chosen) {
            path = chosen;
            made.countDown();
        }

        String await() {
            try {
                made.await();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return null;
            }
            return path;
        }
    }

    private volatile boolean closing;

    @Override
    protected void onDestroy() {
        if (closing) SystemClock.sleep(EXIT_GRACE_MS);
        Process.killProcess(Process.myPid());
        super.onDestroy();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "main"};
    }

    @Override
    protected String[] getArguments() {
        boolean debuggable = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        String arguments = debuggable ? getIntent().getStringExtra(ARGUMENTS_EXTRA) : null;
        return arguments == null || arguments.trim().isEmpty() ? new String[0] : arguments.trim().split("\\s+");
    }

    private volatile Choice picking;

    public boolean importOriginal(final String name, final String original) {
        String problem = null;
        File kept = new File(getFilesDir(), KEPT_COPY);
        if (kept.exists() && readCopy(kept) == null) return true;
        while (true) {
            final Choice choice = new Choice();
            final String said = problem;
            picking = choice;
            runOnUiThread(() -> askForOriginal(choice, name, original, said));
            String picked = choice.await();
            if (picked == null) return false;
            if (picked.equals(NOTHING_PICKED)) {
                problem = null;
                continue;
            }
            final AlertDialog[] busy = new AlertDialog[1];
            runOnUiThread(() -> busy[0] = new AlertDialog.Builder(this).setTitle(name).setMessage("Reading your copy\u2026")
                    .setCancelable(false).show());
            problem = importFrom(Uri.parse(picked));
            runOnUiThread(() -> busy[0].dismiss());
            if (problem == null) return true;
        }
    }

    private void askForOriginal(Choice choice, String name, String original, String problem) {
        String text = name + " needs your own copy of the original, which is not included. Choose " + original
                + ", still packed. This is needed only once.";
        if (problem != null) text = "That file cannot be used: " + problem + ".\n\n" + text;
        AlertDialog.Builder dialog = new AlertDialog.Builder(this).setTitle(name).setMessage(text).setCancelable(false);
        dialog.setPositiveButton("Choose file", (d, which) -> {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            try {
                startActivityForResult(pick, PICK_ORIGINAL);
            } catch (ActivityNotFoundException e) {
                askForOriginal(choice, name, original, "this device has no file chooser");
            }
        });
        dialog.setNegativeButton("Quit", (d, which) -> choice.make(null));
        dialog.show();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_ORIGINAL || picking == null) return;
        boolean chosen = result == RESULT_OK && data != null && data.getData() != null;
        picking.make(chosen ? data.getData().toString() : NOTHING_PICKED);
    }

    private String importFrom(Uri picked) {
        File copy = new File(getCacheDir(), KEPT_COPY);
        try (InputStream in = getContentResolver().openInputStream(picked)) {
            if (in == null) return "it cannot be opened";
            copy(in, copy);
        } catch (IOException | RuntimeException e) {
            return explain(e);
        }
        String problem = readCopy(copy);
        boolean moved = problem == null ? copy.renameTo(new File(getFilesDir(), KEPT_COPY)) : copy.delete();
        if (!moved) Log.w(TAG, "cannot move or delete " + copy);
        return problem;
    }

    private String readCopy(File copy) {
        try (InputStream recipe = getAssets().open(RECIPE)) {
            OriginalImporter.importOriginal(copy, recipe, getFilesDir());
            return null;
        } catch (IOException | RuntimeException | OutOfMemoryError e) {
            return explain(e);
        }
    }

    private static String explain(Throwable e) {
        Log.e(TAG, "cannot import the original", e);
        return e instanceof IOException && e.getMessage() != null ? e.getMessage() : "it cannot be read";
    }

    private static void copy(InputStream in, File to) throws IOException {
        byte[] buffer = new byte[65536];
        try (OutputStream out = new FileOutputStream(to)) {
            for (int n = in.read(buffer); n > 0; n = in.read(buffer)) out.write(buffer, 0, n);
        }
    }

    public void closeApp() {
        closing = true;
        final CountDownLatch closed = new CountDownLatch(1);
        runOnUiThread(() -> {
            finishAndRemoveTask();
            closed.countDown();
        });
        try {
            closed.await(2, java.util.concurrent.TimeUnit.SECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    public String chooseFile(final boolean save, final String title, final String initial) {
        final Choice choice = new Choice();
        final File start = new File(initial), folder = start.getParentFile();
        runOnUiThread(() -> {
            if (save) askForName(choice, title, folder, start.getName());
            else askForFile(choice, title, folder);
        });
        return choice.await();
    }

    private void show(AlertDialog.Builder dialog, Choice choice) {
        dialog.setNegativeButton(android.R.string.cancel, (d, which) -> choice.make(null));
        dialog.setOnCancelListener(d -> choice.make(null));
        dialog.show();
    }

    private void askForName(Choice choice, String title, File folder, String name) {
        final EditText field = new EditText(this);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setText(name);
        field.selectAll();
        FrameLayout frame = new FrameLayout(this);
        int margin = Math.round(FIELD_MARGIN_DP * getResources().getDisplayMetrics().density);
        frame.setPadding(margin, 0, margin, 0);
        frame.addView(field);
        AlertDialog.Builder dialog = new AlertDialog.Builder(this).setTitle(title).setView(frame);
        dialog.setPositiveButton(android.R.string.ok, (d, which) -> {
            String typed = field.getText().toString().trim().replace('/', '-');
            File file = new File(folder, typed);
            if (typed.isEmpty() || typed.startsWith(".") || file.isDirectory()) askForName(choice, title, folder, name);
            else if (file.exists()) askToReplace(choice, title, file);
            else choice.make(file.getPath());
        });
        show(dialog, choice);
    }

    private void askToReplace(Choice choice, String title, File file) {
        AlertDialog.Builder dialog = new AlertDialog.Builder(this).setTitle("Replace \u201c" + file.getName() + "\u201d?");
        dialog.setPositiveButton("Replace", (d, which) -> choice.make(file.getPath()));
        dialog.setNeutralButton("Rename", (d, which) -> askForName(choice, title, file.getParentFile(), file.getName()));
        show(dialog, choice);
    }

    private static File parentOf(File folder) {
        try {
            return folder.getCanonicalFile().getParentFile();
        } catch (IOException e) {
            return folder;
        }
    }

    private boolean isInsideDocuments(File folder) {
        try {
            File documents = getFilesDir().getCanonicalFile(), parent = folder.getCanonicalFile().getParentFile();
            return parent != null && parent.getPath().startsWith(documents.getPath() + File.separator);
        } catch (IOException e) {
            return false;
        }
    }

    private void askForFile(Choice choice, String title, File folder) {
        final List<String> names = new ArrayList<>();
        String[] found = folder.list((dir, name) -> !name.startsWith("."));
        if (found != null) {
            Arrays.sort(found, String.CASE_INSENSITIVE_ORDER);
            names.addAll(Arrays.asList(found));
        }
        if (isInsideDocuments(folder)) names.add(0, PARENT_FOLDER);
        String[] shown = new String[names.size()];
        for (int i = 0; i < shown.length; i++) {
            String name = names.get(i);
            shown[i] = new File(folder, name).isDirectory() ? name + "/" : name;
        }
        AlertDialog.Builder dialog = new AlertDialog.Builder(this).setTitle(shown.length > 0 ? title : title + " (no files)");
        dialog.setItems(shown, (d, which) -> {
            String name = names.get(which);
            File file = name.equals(PARENT_FOLDER) ? parentOf(folder) : new File(folder, name);
            if (file.isDirectory()) askForFile(choice, title, file);
            else choice.make(file.getPath());
        });
        show(dialog, choice);
    }
}
