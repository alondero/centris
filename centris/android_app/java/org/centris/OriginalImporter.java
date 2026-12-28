package org.centris;

import java.io.ByteArrayInputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.CRC32;
import java.util.zip.InflaterInputStream;

final class OriginalImporter implements MacContainers.Finder {
    static final int RECIPE_MAGIC = 0x43524543;

    private static final class Piece {
        int size, crc;
        byte[] bytes;
    }

    private final Piece[] pieces;
    private final DataInputStream recipe;
    private int missing;

    private OriginalImporter(InputStream packedRecipe) throws IOException {
        recipe = new DataInputStream(new InflaterInputStream(packedRecipe));
        if (recipe.readInt() != RECIPE_MAGIC) throw new IOException("the app is damaged");
        pieces = new Piece[recipe.readInt()];
        for (int i = 0; i < pieces.length; i++) {
            pieces[i] = new Piece();
            pieces[i].size = recipe.readInt();
            pieces[i].crc = recipe.readInt();
        }
        missing = pieces.length;
    }

    static void importOriginal(File source, InputStream recipe, File folder) throws IOException {
        OriginalImporter importer = new OriginalImporter(recipe);
        String problem = MacContainers.search(source, importer);
        if (importer.missing > 0) {
            throw new IOException(problem != null ? problem : "it does not hold the release this app was made for");
        }
        importer.writeFiles(folder);
    }

    @Override
    public boolean wants(long size) {
        for (Piece piece : pieces) if (piece.bytes == null && piece.size == size) return true;
        return false;
    }

    @Override
    public void found(byte[] fork) {
        int crc = crcOf(fork);
        for (Piece piece : pieces) {
            if (piece.bytes != null || piece.size != fork.length || piece.crc != crc) continue;
            piece.bytes = fork;
            missing--;
        }
    }

    @Override
    public boolean finished() {
        return missing == 0;
    }

    private static int crcOf(byte[] data) {
        CRC32 crc = new CRC32();
        crc.update(data);
        return (int) crc.getValue();
    }

    private void writeFiles(File folder) throws IOException {
        String inside = folder.getCanonicalPath() + File.separator;
        for (int files = recipe.readInt(); files > 0; files--) {
            File file = new File(folder, recipe.readUTF());
            boolean replace = recipe.readBoolean();
            byte[] content = buildFile();
            if (!file.getCanonicalPath().startsWith(inside)) throw new IOException("the app is damaged");
            if (file.exists() && !replace) continue;
            File parent = file.getParentFile(), partial = new File(parent, file.getName() + ".partial");
            if (!parent.isDirectory() && !parent.mkdirs()) throw new IOException("cannot create " + parent);
            try (OutputStream out = new FileOutputStream(partial)) {
                out.write(content);
            }
            if (!replaceWith(partial, file)) throw new IOException("cannot create " + file);
        }
    }

    private static boolean replaceWith(File partial, File file) {
        return partial.renameTo(file) || file.delete() && partial.renameTo(file);
    }

    private byte[] buildFile() throws IOException {
        byte[] out = new byte[recipe.readInt()];
        int expected = recipe.readInt();
        for (int at = 0; at < out.length;) {
            int own = recipe.readInt();
            recipe.readFully(out, at, own);
            at += own;
            int piece = recipe.readInt(), from = recipe.readInt(), length = recipe.readInt();
            System.arraycopy(pieces[piece].bytes, from, out, at, length);
            at += length;
        }
        if (crcOf(out) != expected) throw new IOException("the app is damaged");
        return out;
    }

    public static void main(String[] args) throws IOException {
        byte[] recipe;
        try (InputStream in = new FileInputStream(args[1])) {
            recipe = new byte[(int) new File(args[1]).length()];
            new DataInputStream(in).readFully(recipe);
        }
        try {
            importOriginal(new File(args[0]), new ByteArrayInputStream(recipe), new File(args[2]));
        } catch (IOException e) {
            System.err.println(e.getMessage());
            System.exit(1);
        }
    }
}
