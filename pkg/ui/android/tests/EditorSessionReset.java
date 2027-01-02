package org.bloodlang.ui;

import android.graphics.Color;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;

// Call run(context) on the UI thread (no native library needed), or runDetach(view) on an
// attached BloodView in a ViewGroup (native library loaded) to also cover
// BloodView.onDetachedFromWindow(). Returns passed checks; throws AssertionError on failure.
public final class EditorSessionReset {
    private int passed;
    private final ArrayList<String> failed = new ArrayList<>();

    private EditorSessionReset() {}

    public static int run(android.content.Context context) {
        BloodView view = new BloodView(context);
        EditorSessionReset t = new EditorSessionReset();
        t.check(view.editor.onCreateInputConnection(new EditorInfo()) == null, "null before sync");
        return t.verify(view.editor, view.editor::resetSession, null, true);
    }

    public static int runDetach(BloodView view) {
        EditorSessionReset t = new EditorSessionReset();
        boolean hosted = view.isAttachedToWindow() && view.getParent() instanceof ViewGroup;
        t.check(hosted, "view attached inside a ViewGroup");
        if (!hosted) return t.finish();
        ViewGroup group = (ViewGroup) view.getParent();
        ViewGroup.LayoutParams lp = view.getLayoutParams();
        return t.verify(view.editor, () -> {
            group.removeView(view);
            t.check(!view.isAttachedToWindow(), "removeView detaches view");
        }, () -> {
            if (lp != null) group.addView(view, lp); else group.addView(view);
            t.check(view.isAttachedToWindow(), "addView reattaches view");
        }, false);
    }

    private int verify(BloodEditor ed, Runnable reset, Runnable reattach, boolean watchAction) {
        ed.sync(state(1L, 5L, "old", "alpha"), 1f, null, null);
        check("alpha".equals(String.valueOf(ed.getText())), "sync A installs alpha");
        InputConnection connA = ed.onCreateInputConnection(new EditorInfo());
        check(connA != null, "session A creates connection");
        if (connA == null) return finish();

        reset.run();
        check(ed.fieldId() == 0L, "reset clears field id");
        check(ed.getVisibility() == View.GONE, "reset hides editor");
        check("".equals(String.valueOf(ed.getText())), "reset clears text");
        check(ed.getHint() == null, "reset clears hint");
        check(ed.onCreateInputConnection(new EditorInfo()) == null, "reset blocks connection");
        if (reattach != null) reattach.run();

        // Same field id and revision so a missed reset looks like an echo.
        ed.sync(state(1L, 5L, "new", "beta"), 1f, null, null);
        check("beta".equals(String.valueOf(ed.getText())), "sync B replaces same id/rev");
        check(ed.getSelectionStart() == 4 && ed.getSelectionEnd() == 4, "sync B caret");

        final int[] edits = {0}, actions = {0};
        TextWatcher watcher = new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) { edits[0]++; }
            @Override public void afterTextChanged(Editable s) {}
        };
        ed.addTextChangedListener(watcher);
        // Replace listener only on a test-owned view; TextView has no getter to restore it.
        if (watchAction) ed.setOnEditorActionListener((v, c, e) -> { actions[0]++; return true; });
        try {
            KeyEvent enter = new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ENTER);
            check(!connA.commitText("x", 1), "stale commitText");
            check(!connA.setComposingText("y", 1), "stale setComposingText");
            check(!connA.beginBatchEdit(), "stale beginBatchEdit");
            check(!connA.endBatchEdit(), "stale endBatchEdit");
            check(!connA.deleteSurroundingText(1, 0), "stale deleteSurroundingText");
            check(!connA.sendKeyEvent(enter), "stale sendKeyEvent");
            check(!connA.performEditorAction(EditorInfo.IME_ACTION_SEND), "stale editor action");
            check(connA.getTextBeforeCursor(4, 0) == null, "stale getTextBeforeCursor");
            check("beta".equals(String.valueOf(ed.getText())), "field B text unchanged");
            check(ed.getSelectionStart() == 4 && ed.getSelectionEnd() == 4, "field B caret");
            check(edits[0] == 0, "no stale text edits");
            if (watchAction) check(actions[0] == 0, "no stale editor actions");

            InputConnection connB = ed.onCreateInputConnection(new EditorInfo());
            check(connB != null && !connB.equals(connA), "session B creates distinct connection");
            if (connB == null) return finish();
            connA.closeConnection();
            check(connB.commitText("!", 1), "fresh commitText");
            check("beta!".equals(String.valueOf(ed.getText())), "fresh commitText updates text");
            check(edits[0] > 0, "fresh commitText notifies watcher");
            if (watchAction) {
                check(connB.performEditorAction(EditorInfo.IME_ACTION_SEND), "fresh editor action");
                check(actions[0] == 1, "fresh editor action notifies listener");
            }
            connB.closeConnection();
        } finally {
            ed.removeTextChangedListener(watcher);
        }
        return finish();
    }

    private void check(boolean ok, String label) { if (ok) passed++; else failed.add(label); }

    private int finish() {
        if (failed.isEmpty()) return passed;
        throw new AssertionError(passed + " passed, " + failed.size() + " failed: " + failed);
    }

    private static byte[] state(long id, long rev, String hint, String value) {
        byte[] h = hint.getBytes(StandardCharsets.UTF_8);
        byte[] v = value.getBytes(StandardCharsets.UTF_8);
        ByteBuffer b = ByteBuffer.allocate(96 + h.length + v.length).order(ByteOrder.LITTLE_ENDIAN);
        b.putLong(id).putLong(rev).putInt(v.length).putInt(v.length);
        for (int i = 0; i < 2; i++) b.putFloat(10).putFloat(20).putFloat(200).putFloat(40);
        b.putFloat(16).putFloat(20).putInt(Color.BLACK).putInt(0).putInt(0).putInt(2); // SEND
        return b.putInt(Color.GRAY).putInt(h.length).putInt(0).putInt(0).put(h).put(v).array();
    }
}
