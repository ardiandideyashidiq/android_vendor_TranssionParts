package com.mtk.bandlock;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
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

    private TextView mTabSim1;
    private TextView mTabSim2;
    private LinearLayout mGsmContainer;
    private LinearLayout mUmtsContainer;
    private LinearLayout mLteContainer;
    private TextView mCountGsm;
    private TextView mCountUmts;
    private TextView mCountLte;
    private TextView mStatusText;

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
        mGsmContainer = findViewById(R.id.container_gsm);
        mUmtsContainer = findViewById(R.id.container_umts);
        mLteContainer = findViewById(R.id.container_lte);
        mCountGsm = findViewById(R.id.count_gsm);
        mCountUmts = findViewById(R.id.count_umts);
        mCountLte = findViewById(R.id.count_lte);
        mStatusText = findViewById(R.id.status_text);

        mTabSim1.setOnClickListener(v -> selectSim(0));
        mTabSim2.setOnClickListener(v -> selectSim(1));

        Button btnRefresh = findViewById(R.id.btn_refresh);
        Button btnApply = findViewById(R.id.btn_apply);
        Button btnReset = findViewById(R.id.btn_reset);

        btnRefresh.setOnClickListener(v -> queryBands());
        btnApply.setOnClickListener(v -> applySelectedBands());
        btnReset.setOnClickListener(v -> resetBands());

        updateSimTabs();
        queryBands();
    }

    @Override
    protected void onDestroy() {
        mExecutor.shutdownNow();
        super.onDestroy();
    }

    private void selectSim(int sim) {
        if (mSelectedSim == sim) {
            return;
        }
        mSelectedSim = sim;
        updateSimTabs();
        queryBands();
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

    private void queryBands() {
        final int sim = mSelectedSim;
        setStatus("Loading SIM " + (sim + 1) + "...");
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
                    renderAllGroups(sup, cur);
                    setStatus("SIM " + (sim + 1) + " · " + sup.length + " masks");
                });
            } catch (Exception e) {
                runOnUiThread(() -> setStatus("Query failed: " + e.getMessage()));
            }
        });
    }

    private void renderAllGroups(long[] sup, long[] cur) {
        mGsmContainer.removeAllViews();
        mUmtsContainer.removeAllViews();
        mLteContainer.removeAllViews();
        mChips.clear();

        addChipGrid(mGsmContainer, EpbseCodec.listSupportedGsm(sup[EpbseCodec.INDEX_GSM]), cur);
        addChipGrid(mUmtsContainer, EpbseCodec.listSupportedUmts(sup[EpbseCodec.INDEX_UMTS]), cur);
        addChipGrid(mLteContainer, EpbseCodec.listSupportedLte(sup), cur);
        updateCounts();
    }

    private void addChipGrid(LinearLayout parent, List<EpbseCodec.BandEntry> entries, long[] cur) {
        int gap = dp(8);
        int chipH = dp(44);
        LinearLayout row = null;

        for (int i = 0; i < entries.size(); i++) {
            if (i % 2 == 0) {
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

            TextView chip = new TextView(this);
            chip.setText(entry.label);
            chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            chip.setGravity(Gravity.CENTER);
            chip.setClickable(true);
            chip.setFocusable(true);
            chip.setSingleLine(true);

            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, chipH, 1f);
            if (i % 2 == 0) {
                clp.rightMargin = gap / 2;
            } else {
                clp.leftMargin = gap / 2;
            }
            chip.setLayoutParams(clp);

            final BandChip bc = new BandChip(entry, chip, initial);
            styleChip(bc);
            chip.setOnClickListener(v -> {
                bc.checked = !bc.checked;
                styleChip(bc);
                updateCounts();
            });
            mChips.add(bc);
            row.addView(chip);
        }

        // Keep odd trailing item aligned to half width.
        if (entries.size() % 2 == 1 && row != null) {
            View spacer = new View(this);
            LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(0, chipH, 1f);
            slp.leftMargin = gap / 2;
            spacer.setLayoutParams(slp);
            row.addView(spacer);
        }
    }

    private void styleChip(BandChip bc) {
        if (bc.checked) {
            bc.view.setBackgroundResource(R.drawable.bg_chip_checked);
            bc.view.setTextColor(getColor(R.color.accent));
            bc.view.setTypeface(null, Typeface.BOLD);
        } else {
            bc.view.setBackgroundResource(R.drawable.bg_chip);
            bc.view.setTextColor(getColor(R.color.chip_text));
            bc.view.setTypeface(null, Typeface.NORMAL);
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
        mCountGsm.setText(gSel + " / " + gTot);
        mCountUmts.setText(uSel + " / " + uTot);
        mCountLte.setText(lSel + " / " + lTot);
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
            toast("Cannot disable all GSM bands");
            return;
        }
        if (mCurrent[EpbseCodec.INDEX_UMTS] != 0 && next[EpbseCodec.INDEX_UMTS] == 0) {
            toast("Cannot disable all UMTS bands");
            return;
        }
        if (EpbseCodec.hasAnyLte(mCurrent) && !EpbseCodec.hasAnyLte(next)) {
            toast("Cannot disable all LTE bands");
            return;
        }
        sendSetCommand(mSelectedSim, next);
    }

    private void resetBands() {
        final int sim = mSelectedSim;
        long[] def = loadDefault(sim);
        if (def == null) {
            toast("No saved default yet");
            return;
        }
        sendSetCommand(sim, def);
    }

    private void sendSetCommand(int sim, long[] values) {
        final String cmd = EpbseCodec.buildSetCommand(values);
        setStatus("Applying...");
        mExecutor.execute(() -> {
            try {
                String out = AtciClient.sendCommands(AtciClient.selectSimCommand(sim), cmd);
                if (!out.contains("OK")) {
                    throw new IllegalStateException("Unexpected reply: " + out);
                }
                runOnUiThread(() -> {
                    toast("Applied");
                    queryBands();
                });
            } catch (Exception e) {
                runOnUiThread(() -> setStatus("Apply failed: " + e.getMessage()));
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

    private void setStatus(String text) {
        mStatusText.setText(text);
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    private static final class BandChip {
        final EpbseCodec.BandEntry entry;
        final TextView view;
        boolean checked;

        BandChip(EpbseCodec.BandEntry entry, TextView view, boolean checked) {
            this.entry = entry;
            this.view = view;
            this.checked = checked;
        }
    }
}
