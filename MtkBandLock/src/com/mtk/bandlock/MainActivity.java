package com.mtk.bandlock;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Insets;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private static final String PREF_NAME = "mtk_band_lock";

    private final ExecutorService mExecutor = Executors.newSingleThreadExecutor();
    private final List<BandCheck> mChecks = new ArrayList<>();

    private Spinner mSimSpinner;
    private LinearLayout mGsmContainer;
    private LinearLayout mUmtsContainer;
    private LinearLayout mLteContainer;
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
        final int padL = root.getPaddingLeft();
        final int padT = root.getPaddingTop();
        final int padR = root.getPaddingRight();
        final int padB = root.getPaddingBottom();
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            Insets sys = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(padL + sys.left, padT + sys.top, padR + sys.right, padB + sys.bottom);
            return insets;
        });

        mSimSpinner = findViewById(R.id.sim_spinner);
        mGsmContainer = findViewById(R.id.container_gsm);
        mUmtsContainer = findViewById(R.id.container_umts);
        mLteContainer = findViewById(R.id.container_lte);
        mStatusText = findViewById(R.id.status_text);

        ArrayAdapter<String> adapter = new ArrayAdapter<>(
                this,
                android.R.layout.simple_spinner_item,
                new String[]{getString(R.string.sim_slot_1), getString(R.string.sim_slot_2)});
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        mSimSpinner.setAdapter(adapter);
        mSimSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                mSelectedSim = pos;
                queryBands();
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {}
        });

        Button btnRefresh = findViewById(R.id.btn_refresh);
        Button btnApply = findViewById(R.id.btn_apply);
        Button btnReset = findViewById(R.id.btn_reset);

        btnRefresh.setOnClickListener(v -> queryBands());
        btnApply.setOnClickListener(v -> applySelectedBands());
        btnReset.setOnClickListener(v -> resetBands());
    }

    @Override
    protected void onDestroy() {
        mExecutor.shutdownNow();
        super.onDestroy();
    }

    private void queryBands() {
        final int sim = mSelectedSim;
        setStatus("Querying SIM " + (sim + 1) + "...");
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
                    renderCheckboxes(sup, cur);
                    setStatus("SIM " + (sim + 1) + " loaded (" + sup.length + " masks)");
                });
            } catch (Exception e) {
                runOnUiThread(() -> setStatus("Query failed: " + e.getMessage()));
            }
        });
    }

    private void renderCheckboxes(long[] sup, long[] cur) {
        mGsmContainer.removeAllViews();
        mUmtsContainer.removeAllViews();
        mLteContainer.removeAllViews();
        mChecks.clear();

        addGroup(mGsmContainer, EpbseCodec.listSupportedGsm(sup[EpbseCodec.INDEX_GSM]), cur);
        addGroup(mUmtsContainer, EpbseCodec.listSupportedUmts(sup[EpbseCodec.INDEX_UMTS]), cur);
        addGroup(mLteContainer, EpbseCodec.listSupportedLte(sup), cur);
    }

    private void addGroup(LinearLayout parent, List<EpbseCodec.BandEntry> entries, long[] cur) {
        for (EpbseCodec.BandEntry entry : entries) {
            CheckBox cb = new CheckBox(this);
            cb.setText(entry.label);
            boolean checked = entry.index < cur.length
                    && (cur[entry.index] & (1L << entry.bit)) != 0L;
            cb.setChecked(checked);
            parent.addView(cb);
            mChecks.add(new BandCheck(entry, cb));
        }
    }

    private void applySelectedBands() {
        if (mSupported == null || mCurrent == null) {
            toast("Refresh first");
            return;
        }
        long[] next = new long[mSupported.length];
        for (BandCheck bc : mChecks) {
            if (bc.checkBox.isChecked() && bc.entry.index < next.length) {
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
        setStatus("Applying " + cmd + " ...");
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

    private void setStatus(String text) {
        mStatusText.setText(text);
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    private static final class BandCheck {
        final EpbseCodec.BandEntry entry;
        final CheckBox checkBox;

        BandCheck(EpbseCodec.BandEntry entry, CheckBox checkBox) {
            this.entry = entry;
            this.checkBox = checkBox;
        }
    }
}
