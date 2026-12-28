package org.centris;

import android.app.AlertDialog;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.Process;
import android.text.InputType;
import android.util.Log;
import android.widget.EditText;
import android.widget.FrameLayout;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Scanner;
import java.util.concurrent.CountDownLatch;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public class CentrisActivity extends SDLActivity {
    private static final String TAG = "centris";
    private static final String DATA_ARCHIVE = "data.zip";
    private static final String UNPACKED_MARK = ".unpacked";
    private static final String ARGUMENTS_EXTRA = "args";
    private static final String PARENT_FOLDER = "..";
    private static final int FIELD_MARGIN_DP = 20;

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

    @Override
    protected void onCreate(Bundle state) {
        try {
            unpackDocuments();
        } catch (IOException e) {
            Log.e(TAG, "cannot unpack the program's documents", e);
        }
        super.onCreate(state);
    }

    @Override
    protected void onDestroy() {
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

    private String installedVersion() {
        try {
            return Long.toString(getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime);
        } catch (PackageManager.NameNotFoundException e) {
            return "";
        }
    }

    private static String readText(File file) {
        try (Scanner scanner = new Scanner(new FileInputStream(file), "UTF-8")) {
            return scanner.hasNextLine() ? scanner.nextLine() : "";
        } catch (IOException e) {
            return "";
        }
    }

    private void unpackDocuments() throws IOException {
        File root = getFilesDir(), mark = new File(root, UNPACKED_MARK);
        String version = installedVersion();
        if (!version.isEmpty() && version.equals(readText(mark))) return;
        String inside = root.getCanonicalPath() + File.separator;
        try (ZipInputStream zip = new ZipInputStream(getAssets().open(DATA_ARCHIVE))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                File file = new File(root, entry.getName());
                if (!file.getCanonicalPath().startsWith(inside)) throw new IOException("bad name " + entry.getName());
                if (entry.isDirectory() || file.exists()) continue;
                File folder = file.getParentFile(), partial = new File(folder, file.getName() + ".partial");
                if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("cannot create " + folder);
                copy(zip, partial);
                if (!partial.renameTo(file)) throw new IOException("cannot create " + file);
            }
        }
        try (OutputStream out = new FileOutputStream(mark)) {
            out.write(version.getBytes("UTF-8"));
        }
    }

    private static void copy(InputStream in, File to) throws IOException {
        byte[] buffer = new byte[65536];
        try (OutputStream out = new FileOutputStream(to)) {
            for (int n = in.read(buffer); n > 0; n = in.read(buffer)) out.write(buffer, 0, n);
        }
    }

    public void closeApp() {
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
            if (typed.isEmpty() || typed.startsWith(".")) askForName(choice, title, folder, name);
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
