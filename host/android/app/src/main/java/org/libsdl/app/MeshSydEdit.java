package org.libsdl.app;

import android.content.Context;
import android.text.InputType;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.RelativeLayout;

/**
 * SDL's hidden text field, with the input type MeshSyd wants for the field that is open: a message gets sentence
 * capitals; everything else (passwords, console commands, server, IDs, names) gets none and no autocorrect.
 * SDL's own field asks for plain multi-line text, which some keyboards (Fire) capitalize anyway.
 * Lives in SDL's package to extend its package-private DummyEdit; installed as SDLActivity.mTextEdit before SDL
 * creates its own (setKind runs before SDL_StartTextInput's task on the UI thread).
 */
public class MeshSydEdit extends DummyEdit {
    static final int KIND_FIELD = 0, KIND_MESSAGE = 1;
    private static int kind = KIND_FIELD;

    public MeshSydEdit(Context c) { super(c); }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
        InputConnection c = super.onCreateInputConnection(outAttrs);
        outAttrs.inputType = kind == KIND_MESSAGE
                ? InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                : InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
        return c;
    }

    /** UI thread. The keyboard re-reads the input type if it changed while shown. */
    public static void setKind(Context ctx, int k) {
        boolean changed = k != kind;
        kind = k;
        if (SDLActivity.mTextEdit == null && SDLActivity.mLayout != null) {
            SDLActivity.mTextEdit = new MeshSydEdit(SDL.getContext());
            SDLActivity.mLayout.addView(SDLActivity.mTextEdit, new RelativeLayout.LayoutParams(1, 1));
        } else if (changed && SDLActivity.mTextEdit != null) {
            InputMethodManager imm = (InputMethodManager) ctx.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.restartInput(SDLActivity.mTextEdit);
        }
    }
}
