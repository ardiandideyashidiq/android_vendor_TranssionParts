package com.mtk.bandlock;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.os.Bundle;
import android.transition.AutoTransition;
import android.transition.TransitionManager;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.animation.DecelerateInterpolator;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private static final String PREF_NAME = "mtk_band_lock";

    private final ExecutorService mExecutor = Executors.newSingleThreadExecutor();
    private final List<BandChip> mChips = new ArrayList<>();
    private final DecelerateInterpolator mEase = new DecelerateInterpolator();

    private TextView mTabSim1;
    private TextView mTabSim2;
    private LinearLayout mCardsContainer;
    private LinearLayout mGsmContainer;
    private LinearLayout mUmtsContainer;
    private LinearLayout mLteContainer;
    private TextView mCountGsm;
    private TextView mCountUmts;
    private TextView mCountLte;
    private TextView mChevronGsm;
    private TextView mChevronUmts;
    private TextView mChevronLte;

    private int mSelectedSim = 0;
    private long[] mSupported;
    private long[] mCurrent;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        setContentView(R.layout.activity_band_lock);

        final View root = findViewById(R.id.root_layout);
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(sys.left, sys.top, sys.right, sys.bottom);
            return insets;
        });

        mTabSim1 = findViewById(R.id.tab_sim1);
        mTabSim2 = findViewById(R.id.tab_sim2);
        mCardsContainer = findViewById(R.id.cards_container);
        mGsmContainer = findViewById(R.id.container_gsm);
        mUmtsContainer = findViewById(R.id.container_umts);
        mLteContainer = findViewById(R.id.container_lte);
        mCountGsm = findViewById(R.id.count_gsm);
        mCountUmts = findViewById(R.id.count_umts);
        mCountLte = findViewById(R.id.count_lte);
        mChevronGsm = findViewById(R.id.chevron_gsm);
        mChevronUmts = findViewById(R.id.chevron_umts);
        mChevronLte = findViewById(R.id.chevron_lte);

        bindAccordion(findViewById(R.id.header_gsm), mGsmContainer, mChevronGsm);
        bindAccordion(findViewById(R.id.header_umts), mUmtsContainer, mChevronUmts);
        bindAccordion(findViewById(R.id.header_lte), mLteContainer, mChevronLte);

        mTabSim1.setOnClickListener(v -> selectSim(0));
        mTabSim2.setOnClickListener(v -> selectSim(1));

        Button btnRefresh = findViewById(R.id.btn_refresh);
        Button btnApply = findViewById(R.id.btn_apply);
        Button btnReset = findViewById(R.id.btn_reset);

        btnRefresh.setOnClickListener(v -> {
            pulseButton(btnRefresh);
            queryBands(0);
        });
        btnApply.setOnClickListener(v -> applySelectedBands());
        btnReset.setOnClickListener(v -> resetBands());

        updateSimTabs();
        queryBands(0);
    }

    @Override
    protected void onDestroy() {
        mExecutor.shutdownNow();
        super.onDestroy();
    }

    private void bindAccordion(View header, final View content, final TextView chevron) {
        header.setOnClickListener(v -> {
            AutoTransition tr = new AutoTransition();
            tr.setDuration(180);
            TransitionManager.beginDelayedTransition(mCardsContainer, tr);
            boolean show = content.getVisibility() != View.VISIBLE;
            content.setVisibility(show ? View.VISIBLE : View.GONE);
            chevron.animate().rotation(show ? 0f : -90f).setDuration(180).start();
        });
    }

    private void selectSim(int sim) {
        if (mSelectedSim == sim) {
            return;
        }
        int dir = sim > mSelectedSim ? 1 : -1;
        mSelectedSim = sim;
        updateSimTabs();
        queryBands(dir);
    }

    private void updateSimTabs() {
        boolean isSim1 = mSelectedSim == 0;
        mTabSim1.setBackgroundResource(isSim1 ? R.drawable.bg_segment_active : 0);
        mTabSim1.setTextColor(getColor(isSim1 ? R.color.text_primary : R.color.text_secondary));
        mTabSim1.setTypeface(null, isSim1 ? Typeface.BOLD : Typeface.NORMAL);

        mTabSim2.setBackgroundResource(!isSim1 ? R.drawable.bg_segment_active : 0);
        mTabSim2.setTextColor(getColor(!isSim1 ? R.color.text_primary : R.color.text_secondary));
        mTabSim2.setTypeface(null, !isSim1 ? Typeface.BOLD : Typeface.NORMAL);
    }

    private void pulseButton(View v) {
        v.animate().scaleX(0.95f).scaleY(0.95f).setDuration(80).withEndAction(
                () -> v.animate().scaleX(1f).scaleY(1f).setDuration(120).start()).start();
    }

    private void animateCardsIn(int dir) {
        float offset = dir == 0 ? dp(10) : dir * dp(18);
        if (dir == 0) {
            mCardsContainer.setTranslationY(offset);
            mCardsContainer.setTranslationX(0f);
        } else {
            mCardsContainer.setTranslationX(offset);
            mCardsContainer.setTranslationY(0f);
        }
        mCardsContainer.setAlpha(0.2f);
        mCardsContainer.animate()
                .alpha(1f)
                .translationX(0f)
                .translationY(0f)
                .setDuration(220)
                .setInterpolator(mEase)
                .start();
    }

    private void queryBands(final int animDir) {
        final int sim = mSelectedSim;
        mCardsContainer.animate().alpha(0.45f).setDuration(120).start();
        mExecutor.execute(() -> {
            try {
                String sel = AtciClient.selectSimCommand(sim);
                String supOut = AtciClient.sendCommands(sel, "AT+EPBSE=?");
                String curOut = AtciClient.sendCommands(sel, "AT+EPBSE?");
                long[] sup = EpbseCodec.parseResponse(supOut);
                long[] cur = EpbseCodec.parseResponse(curOut);
                if (sup == null || cur == null) {
                    throw new IllegalStateException("Invalid +EPBSE response");
                }
                saveDefaultIfMissing(sim, cur);
                runOnUiThread(() -> {
                    mSupported = sup;
                    mCurrent = cur;
                    mGsmContainer.post(() -> {
                        renderAllGroups(sup, cur);
                        animateCardsIn(animDir);
                    });
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    mCardsContainer.animate().alpha(1f).setDuration(120).start();
                    toast("Failed: " + e.getMessage());
                });
            }
        });
    }

    private int computeCols(LinearLayout container, int minChipDp, int maxCols) {
        int widthPx = container.getWidth();
        if (widthPx <= 0) {
            widthPx = getResources().getDisplayMetrics().widthPixels - dp(68);
        }
        int cols = widthPx / dp(minChipDp);
        if (cols < 2) cols = 2;
        if (cols > maxCols) cols = maxCols;
        return cols;
    }

    private void renderAllGroups(long[] sup, long[] cur) {
        mGsmContainer.removeAllViews();
        mUmtsContainer.removeAllViews();
        mLteContainer.removeAllViews();
        mChips.clear();

        int gsmCols = computeCols(mGsmContainer, 128, 4);
        int bandCols = computeCols(mLteContainer, 96, 5);

        addChipGrid(mGsmContainer, EpbseCodec.listSupportedGsm(sup[EpbseCodec.INDEX_GSM]), cur, gsmCols);
        addChipGrid(mUmtsContainer, EpbseCodec.listSupportedUmts(sup[EpbseCodec.INDEX_UMTS]), cur, bandCols);
        addChipGrid(mLteContainer, EpbseCodec.listSupportedLte(sup), cur, bandCols);
        updateCounts();
    }

    private void addChipGrid(
            LinearLayout parent, List<EpbseCodec.BandEntry> entries, long[] cur, int cols) {
        int gap = dp(7);
        int chipH = dp(48);
        LinearLayout row = null;

        for (int i = 0; i < entries.size(); i++) {
            int col = i % cols;
            if (col == 0) {
                row = new LinearLayout(this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT);
                if (i > 0) {
                    rlp.topMargin = gap;
                }
                row.setLayoutParams(rlp);
                parent.addView(row);
            }

            final EpbseCodec.BandEntry entry = entries.get(i);
            final boolean initial = entry.index < cur.length
                    && (cur[entry.index] & (1L << entry.bit)) != 0L;

            LinearLayout chip = new LinearLayout(this);
            chip.setOrientation(LinearLayout.VERTICAL);
            chip.setGravity(Gravity.CENTER);
            chip.setClickable(true);
            chip.setFocusable(true);

            TextView title = new TextView(this);
            title.setText(entry.label);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            title.setGravity(Gravity.CENTER);
            title.setSingleLine(true);
            chip.addView(title);

            TextView sub = null;
            if (!entry.freq.isEmpty()) {
                sub = new TextView(this);
                sub.setText(entry.freq);
                sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
                sub.setGravity(Gravity.CENTER);
                sub.setSingleLine(true);
                chip.addView(sub);
            }

            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, chipH, 1f);
            if (col > 0) clp.leftMargin = gap / 2;
            if (col < cols - 1) clp.rightMargin = gap / 2;
            chip.setLayoutParams(clp);

            final BandChip bc = new BandChip(entry, chip, title, sub, initial);
            styleChip(bc);
            chip.setOnClickListener(v -> {
                bc.checked = !bc.checked;
                styleChip(bc);
                updateCounts();
                pulseButton(chip);
            });
            mChips.add(bc);
            row.addView(chip);
        }

        int rem = entries.size() % cols;
        if (rem != 0 && row != null) {
            for (int j = rem; j < cols; j++) {
                View spacer = new View(this);
                LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(0, chipH, 1f);
                slp.leftMargin = gap / 2;
                if (j < cols - 1) slp.rightMargin = gap / 2;
                spacer.setLayoutParams(slp);
                row.addView(spacer);
            }
        }
    }

    private void styleChip(BandChip bc) {
        if (bc.checked) {
            bc.container.setBackgroundResource(R.drawable.bg_chip_checked);
            bc.title.setTextColor(getColor(R.color.chip_checked_text));
            bc.title.setTypeface(null, Typeface.BOLD);
            if (bc.sub != null) {
                bc.sub.setTextColor(getColor(R.color.chip_checked_text));
                bc.sub.setAlpha(0.75f);
            }
        } else {
            bc.container.setBackgroundResource(R.drawable.bg_chip);
            bc.title.setTextColor(getColor(R.color.chip_text));
            bc.title.setTypeface(null, Typeface.NORMAL);
            if (bc.sub != null) {
                bc.sub.setTextColor(getColor(R.color.chip_text));
                bc.sub.setAlpha(0.7f);
            }
        }
    }

    private void updateCounts() {
        int gSel = 0, gTot = 0, uSel = 0, uTot = 0, lSel = 0, lTot = 0;
        for (BandChip bc : mChips) {
            if (bc.entry.index == EpbseCodec.INDEX_GSM) {
                gTot++;
                if (bc.checked) gSel++;
            } else if (bc.entry.index == EpbseCodec.INDEX_UMTS) {
                uTot++;
                if (bc.checked) uSel++;
            } else {
                lTot++;
                if (bc.checked) lSel++;
            }
        }
        mCountGsm.setText(gSel + "/" + gTot);
        mCountUmts.setText(uSel + "/" + uTot);
        mCountLte.setText(lSel + "/" + lTot);
    }

    private void applySelectedBands() {
        if (mSupported == null || mCurrent == null) {
            toast("Refresh first");
            return;
        }
        long[] next = new long[mSupported.length];
        for (BandChip bc : mChips) {
            if (bc.checked && bc.entry.index < next.length) {
                next[bc.entry.index] |= (1L << bc.entry.bit);
            }
        }
        if (mCurrent[EpbseCodec.INDEX_GSM] != 0 && next[EpbseCodec.INDEX_GSM] == 0) {
            toast("Keep at least 1 GSM band");
            return;
        }
        if (mCurrent[EpbseCodec.INDEX_UMTS] != 0 && next[EpbseCodec.INDEX_UMTS] == 0) {
            toast("Keep at least 1 UMTS band");
            return;
        }
        if (EpbseCodec.hasAnyLte(mCurrent) && !EpbseCodec.hasAnyLte(next)) {
            toast("Keep at least 1 LTE band");
            return;
        }
        sendSetCommand(mSelectedSim, next);
    }

    private void resetBands() {
        final int sim = mSelectedSim;
        long[] def = loadDefault(sim);
        if (def == null) {
            toast("No saved default");
            return;
        }
        sendSetCommand(sim, def);
    }

    private void sendSetCommand(int sim, long[] values) {
        final String cmd = EpbseCodec.buildSetCommand(values);
        mCardsContainer.animate().alpha(0.45f).setDuration(120).start();
        mExecutor.execute(() -> {
            try {
                String out = AtciClient.sendCommands(AtciClient.selectSimCommand(sim), cmd);
                if (!out.contains("OK")) {
                    throw new IllegalStateException("Unexpected reply: " + out);
                }
                runOnUiThread(() -> {
                    toast("Applied");
                    queryBands(0);
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    mCardsContainer.animate().alpha(1f).setDuration(120).start();
                    toast("Failed: " + e.getMessage());
                });
            }
        });
    }

    private void saveDefaultIfMissing(int sim, long[] cur) {
        SharedPreferences sp = getSharedPreferences(PREF_NAME, MODE_PRIVATE);
        String key = "default_sim_" + sim;
        if (sp.contains(key)) {
            return;
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < cur.length; i++) {
            if (i > 0) {
                sb.append(',');
            }
            sb.append(Long.toUnsignedString(cur[i]));
        }
        sp.edit().putString(key, sb.toString()).apply();
    }

    private long[] loadDefault(int sim) {
        SharedPreferences sp = getSharedPreferences(PREF_NAME, MODE_PRIVATE);
        String raw = sp.getString("default_sim_" + sim, null);
        if (raw == null || raw.isEmpty()) {
            return null;
        }
        String[] parts = raw.split(",");
        long[] out = new long[parts.length];
        for (int i = 0; i < parts.length; i++) {
            out[i] = Long.parseUnsignedLong(parts[i].trim());
        }
        return out;
    }

    private int dp(int value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    private static final class BandChip {
        final EpbseCodec.BandEntry entry;
        final LinearLayout container;
        final TextView title;
        final TextView sub;
        boolean checked;

        BandChip(EpbseCodec.BandEntry entry, LinearLayout container, TextView title,
                 TextView sub, boolean checked) {
            this.entry = entry;
            this.container = container;
            this.title = title;
            this.sub = sub;
            this.checked = checked;
        }
    }
}
