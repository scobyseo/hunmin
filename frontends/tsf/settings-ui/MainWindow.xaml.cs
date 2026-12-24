// SPDX-FileCopyrightText: 2026 hunmin contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
//
// The settings UI (issue #71), maintainer rulings 2026-10-17:
//   - a separate WinUI 3 exe (no engine linking, no candidate logic) that
//     edits the configuration store (frontends/tsf/src/config.h contract);
//   - the mode-toggle key row is ONE configurable binding set by key
//     capture ("한영 전환 키는 하나만 선택해도 되고, 복잡하게 입력하는 게
//     아니라 키 입력 방식을 사용하자") — the store keeps the
//     v1:<vk>:<mods> ';' list grammar, the UI manages one entry, and the
//     adapter appends the implicit bare Han/Eng platform alternate (the
//     unkillable physical key);
//   - compact sizing (~480-560 px wide); the measured window rect is in
//     tests/manual-checklists/tsf-settings-window.md.
using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Input;
using Windows.System;
using Microsoft.Win32;
using System.Diagnostics;
using System.Threading;

namespace Hunmin.Tsf.SettingsUi;
public partial class MainWindow : Window
{
    const string RegRoot = "Software\\Hunmin\\TSF";
    const string ValHangul = "HangulLayout";
    const string ValLatin = "LatinLayout";
    const string ValToggle = "HangulEngKeys";
    public record SlotRow(string Id, string Label);

    bool _capturing;
    int _capturedVk = -1;
    int _capturedMods = 0;
    bool _uncaptured; // capture cleared a previously stored binding
    /* Which row the capture fills: 0 = the toggle key, 1 = the Hanja key
     * (issue #67's store value, same grammar). ESC keeps the stored one. */
    int _captureTargetRow = 0;
    const string ValHanja = "HanjaKey";
    /* The commit unit (issue #128): "word" (default) or "syllable". */
    const string ValCommit = "CommitUnit";
    /* Restore() writes the combo's selection, and SelectionChanged fires for
     * that too; the flag keeps a restore from being saved back as an edit. */
    bool _restoringCommit;

    /* #498/FE26 extended rows and HostState read-back. The settings exe never
     * links the engine; it reads stored preferences and the TIP's published
     * HostState registry channel. */
    const string ValAutoSwitch = "Autoswitch";
    const string ValSpecialMods = "SpecialMods";
    const string ValCandShown = "CandidateShownMax";
    const string ValCandList = "CandidateListMax";
    const string ValCandExact = "CandidateShowExact";
    const string ValCandMargin = "CandidateMinMarginMilli";
    const string ValCandDist0 = "CandidateGuardDist0";
    const string ValCandSuppress = "CandidateGuardSuppressValid";
    const string ValCandRadius = "CandidateEditRadius";
    const string ValSelectKeys = "CandidateSelectKeys";
    const string ValSuggestion = "SuggestionRecord";
    const string ValSuggestionReset = "SuggestionReset";
    const string ValRevision = "ConfigRevision";
    ToggleSwitch? _autoswitchRow;
    ComboBox? _specialAutoRow;
    ComboBox? _specialVoiceRow;
    TextBox? _candShownBox;
    TextBox? _candListBox;
    CheckBox? _candExactBox;
    TextBox? _candMarginBox;
    CheckBox? _candDist0Box;
    CheckBox? _candSuppressBox;
    CheckBox? _candRadiusBox;
    TextBox? _selectKeysBox;
    CheckBox? _suggestionRow;
    Button? _suggestionResetButton;
    TextBlock? _hostStateText;
    readonly Dictionary<string, string?> _loadedValues = new();
    readonly Dictionary<string, string?> _lastWrittenOld = new();

    static readonly string[] SpecialModNames = { "", "ctrl", "alt", "shift", "ctrl+alt", "super" };
    static readonly string[] SpecialModLabels = { "엔진 기본", "Ctrl", "Alt", "Shift", "Ctrl+Alt", "Win" };

    public MainWindow()
    {
        InitializeComponent();
        Title = "Hunmin TSF settings";
        // Key capture rides the root panel's KeyDown: the window has focus
        // while capturing, no global hook (maintainer instruction).
        var root = (Panel)Scroller.Content;
        root.KeyDown += Root_KeyDown;
        // The ScrollViewer measures its content with infinite height, which
        // would collapse the star rows; sizing the grid to the viewport (never
        // below its minimum) keeps the stretch behaviour AND gets a scrollbar
        // when the window is dragged under it (maintainer, 2026-10-25).
        Scroller.SizeChanged += (_, _) => FitContent();
        root.Loaded += (_, _) => root.Focus(FocusState.Programmatic);
        LoadLayouts();
        BuildExtendedRows();
        Restore();
    }

    // ---- compact sizing: measured post-layout, one shot ----
    // Called from App.OnLaunched via the DispatcherQueue after Activate;
    // ResizeClient only sticks down to the content's natural measure, so
    // the panel is pinned narrow here first.
    // The panel's minimum, in DIPs. Below this the ScrollViewer scrolls instead
    // of the rows crushing; above it the grid follows the window.
    const double MinContentWidth = 400;
    const double MinContentHeight = 520;

    void FitContent()
    {
        // Exactly the viewport, never a DIP more: the ScrollViewer owns the
        // padding, so nothing of the grid hangs past its clip.
        RootGrid.Width = Math.Max(Scroller.ViewportWidth, MinContentWidth);
        RootGrid.Height = Math.Max(Scroller.ViewportHeight, MinContentHeight);
    }

    public void Compact()
    {
        try
        {
            // NO fixed Width on the root: pinning it (420 px) is what stopped
            // the window scaling -- the layout kept the pinned width while the
            // frame grew, so every row stayed narrow and the action buttons
            // stayed behind their labels (maintainer, 2026-10-25). The rows
            // stretch; only the initial client size is chosen here.
            // ResizeClient input scales with the display's DPI factor
            // (measured on this host: (500,600) -> 625x750 client px);
            // 420x560 requests land the on-screen window inside the quoted
            // 480-560 px band; 540 tall since issue #67 added the Hanja-key
            // row (the previous 500 clipped the closing rows. measured).
            AppWindow.ResizeClient(new Windows.Graphics.SizeInt32(440, 600));
            var s = AppWindow.Size;
            LogDebug($"Compact client reserve w={s.Width} h={s.Height}");
        }
        catch (Exception ex)
        {
            LogDebug("Compact FAILED: " + ex.Message);
        }
    }

    static void LogDebug(string msg)
    {
        try
        {
            File.AppendAllText(Path.Combine(AppContext.BaseDirectory, "settings-ui-debug.log"),
                DateTime.Now.ToString("HH:mm:ss.fff ") + msg + Environment.NewLine);
        }
        catch { /* diagnostics only */ }
    }

    // ---- key capture ----
    void ToggleKeyChange_Click(object sender, RoutedEventArgs e)
    {
        _captureTargetRow = 0;
        _capturing = true;
        CaptureHint.Text = "키를 누르세요… (ESC 취소)";
    }

    void HanjaKeyChange_Click(object sender, RoutedEventArgs e)
    {
        _captureTargetRow = 1;
        _capturing = true;
        HanjaCaptureHint.Text = "키를 누르세요… (ESC 취소)";
    }

    static bool IsModifierKey(VirtualKey k) => k is
        VirtualKey.Shift or VirtualKey.LeftShift or VirtualKey.RightShift or
        VirtualKey.Control or VirtualKey.LeftControl or VirtualKey.RightControl or
        VirtualKey.Menu or VirtualKey.LeftMenu or VirtualKey.RightMenu or
        VirtualKey.LeftWindows or VirtualKey.RightWindows or VirtualKey.Application;

    static int ModsNow()
    {
        int m = 0;
        if (IsDown(0x10)) m |= 0x1; // VK_SHIFT
        if (IsDown(0x11)) m |= 0x2; // VK_CONTROL
        if (IsDown(0x12)) m |= 0x4; // VK_MENU (either Alt side)
        return m;
        [DllImport("user32.dll")]
        static extern short GetKeyState(int nVirtKey);
        static bool IsDown(int vk) => (GetKeyState(vk) & 0x8000) != 0;
    }

    void Root_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (!_capturing)
            return;
        e.Handled = true;
        if (e.KeyStatus.WasKeyDown)
            return; // auto-repeat: swallow (keybinding.h repeat rule)
        if (e.Key == VirtualKey.Escape)
        {
            _capturing = false;
            if (_captureTargetRow == 0)
                CaptureHint.Text = "";
            else
                HanjaCaptureHint.Text = "";
            Restore(); // dismissed capture keeps the stored binding
            return;
        }
        if (IsModifierKey(e.Key))
            return; // modifier-only: wait for the non-modifier key (Android rule)
        if ((int)e.Key == 229)
        {
            /* VirtualKey.ProcessKey: an active Korean IME surfaces its own
             * processed keys (the physical 한/Hanja keys) under this code,
             * and WinUI has no IMM32 to recover the real key. Record
             * nothing — the user's first capture stored v1:229:0, which
             * binds nothing (measured). */
            if (_captureTargetRow == 0)
                CaptureHint.Text = "이 키는 IME가 가로챕니다: 다른 조합을 누르세요";
            else
                HanjaCaptureHint.Text = "이 키는 IME가 가로챕니다: 다른 조합을 누르세요";
            return;
        }
        _capturedVk = (int)e.Key;
        _capturedMods = ModsNow();
        _capturing = false;
        _uncaptured = false;
        if (_captureTargetRow == 0)
        {
            CaptureHint.Text = "";
            ToggleKeyLabel.Text = Describe(_capturedVk, _capturedMods)
                + $" (v1:{_capturedVk}:{_capturedMods})";
        }
        else
        {
            _hanjaVk = (int)e.Key;
            _hanjaMods = ModsNow();
            _hanjaCaptured = true;
            HanjaCaptureHint.Text = "";
            HanjaKeyLabel.Text = Describe(_hanjaVk, _hanjaMods)
                + $" (v1:{_hanjaVk}:{_hanjaMods})";
        }
    }

    // vk+mods -> label (stored backtick: the label strings are the manual
    // checklist's expected text).
    static string Describe(int vk, int mods)
    {
        string prefix = "";
        if ((mods & 0x1) != 0) prefix += "Shift+";
        if ((mods & 0x2) != 0) prefix += "Ctrl+";
        if ((mods & 0x4) != 0) prefix += "Alt+";
        var baseName = vk switch
        {
            21 => "한/영",           // VK_HANGEUL (HangulMode)
            25 => "한자",            // VK_HANJA — the candidate-window default key
            165 => "오른쪽 Alt",      // VK_RMENU
            164 => "왼쪽 Alt",       // VK_LMENU
            32 => "Space",
            112 => "F1", 113 => "F2", 114 => "F3", 115 => "F4",
            116 => "F5", 117 => "F6", 118 => "F7", 119 => "F8",
            120 => "F9", 121 => "F10", 122 => "F11", 123 => "F12",
            >= 48 and <= 57 => ((char)vk).ToString(),
            >= 65 and <= 90 => ((char)vk).ToString(),
            _ => null,
        };
        return baseName is null ? "?" : prefix + baseName;
    }

    // The store grammar stays a list; one UI entry == one entry in it (the
    // adapter still appends the bare Han/Eng platform alternate).
    static (int vk, int mods)? ParseSingle(string store)
    {
        foreach (var part in store.Split(';'))
        {
            var bits = part.Trim().Split(':');
            if (bits.Length == 3 && bits[0] == "v1"
                && int.TryParse(bits[1], out var vk) && int.TryParse(bits[2], out var mods))
                return (vk, mods);
        }
        return null;
    }

    // ---- layouts ----
    /// A candidate data directory is only usable when it carries layout files.
    /// Measured 2026-10-25: the dev run resolved to a sibling `data` directory
    /// that existed but was EMPTY (no `layouts/`), so the lists came up with zero
    /// rows and the window showed two blank boxes -- the same "stale partial data
    /// tree" the deployed path is warned about. Existence is not evidence.
    static bool HasLayouts(string dir)
    {
        var layouts = Path.Combine(dir, "layouts");
        return Directory.Exists(layouts) &&
               Directory.EnumerateFiles(layouts, "*.json").Any();
    }

    static string DataDir()
    {
        var args = Environment.GetCommandLineArgs();
        for (int i = 0; i + 1 < args.Length; i++)
            if (args[i] == "--data")
                return args[i + 1];

        var env = Environment.GetEnvironmentVariable("HUNMIN_DATA_DIR");
        if (env is { Length: > 0 })
            return env;

        var exedir = AppContext.BaseDirectory;
        var local = Path.Combine(exedir, "data");
        if (HasLayouts(local))
            return local;
        var sibling = Path.Combine(exedir, "..", "data"); // deployed: <dll dir>\data
        if (HasLayouts(sibling))
            return sibling;
        /* Dev-checkout climb (the same rule the DLL's loader applies): this
         * project publishes to settings-ui\publish, four levels above which
         * the repo's libhunmin\data lives. Without the climb the dev-run UI
         * had an EMPTY layout list — measured 2026-10-18, the status the
         * user reported ("layout list is not displayed"). */
        var dir = Path.GetFullPath(exedir);
        // Eight, not six: an in-tree `dotnet build` puts the exe at
        // bin/Debug/net8.0-windows10.0.19041.0/win-x64, which is SEVEN levels
        // under the repo root -- at six the climb stopped at frontends/ and the
        // layout lists came up empty (measured 2026-10-25).
        for (int i = 0; i < 8 && dir is { Length: > 3 }; i++)
        {
            dir = Path.GetDirectoryName(dir)!;
            var candidate = Path.Combine(dir, "libhunmin", "data");
            if (HasLayouts(candidate))
                return candidate;
        }
        return sibling; // the last documented default, so callers stay honest
    }

    void LoadLayouts()
    {
        var dir = DataDir();
        var (hangul, latin) = ParseLayouts(dir);
        HangulList.ItemsSource = hangul;
        LatinList.ItemsSource = latin;
        LogDebug($"layouts dir={dir} hangul={hangul.Count} latin={latin.Count}");
    }

    public static (List<SlotRow> hangul, List<SlotRow> latin) ParseLayouts(string dataDir)
    {
        var hangul = new List<SlotRow>();
        var latin = new List<SlotRow>();
        var layouts = Path.Combine(dataDir, "layouts");
        if (!Directory.Exists(layouts))
            return (hangul, latin);

        foreach (var file in Directory.EnumerateFiles(layouts, "*.json"))
        {
            JsonDocument doc;
            try
            {
                doc = JsonDocument.Parse(File.ReadAllText(file));
            }
            catch (JsonException)
            {
                continue; // malformed layout file: skip, not a crash
            }

            using (doc)
            {
                string id = doc.RootElement.TryGetProperty("id", out var idEl)
                    ? idEl.GetString() ?? "" : "";
                if (id.Length == 0) continue;

                string nameKo = doc.RootElement.TryGetProperty("name", out var nameEl)
                    && nameEl.ValueKind == JsonValueKind.Object
                    && nameEl.TryGetProperty("ko", out var koEl)
                    ? koEl.GetString() ?? "" : "";

                string mode = doc.RootElement.TryGetProperty("mode", out var modeEl)
                    ? modeEl.GetString() ?? "" : "";

                string label = string.Concat(
                    nameKo.Length > 0 ? nameKo : id, " (", id, ")");
                if (mode == "hangul") hangul.Add(new SlotRow(id, label));
                else if (mode == "latin") latin.Add(new SlotRow(id, label));
            }
        }
        hangul.Sort((a, b) => string.CompareOrdinal(a.Id, b.Id));
        latin.Sort((a, b) => string.CompareOrdinal(a.Id, b.Id));
        return (hangul, latin);
    }

    void Restore()
    {
        _capturedVk = -1;
        _capturedMods = 0;
        _storedHasToggle = false;
        _storedToggle = "";
        _storedHasHanja = false;
        _storedHanja = "";
        using var key = Registry.CurrentUser.OpenSubKey(RegRoot);
        Select(HangulList, key?.GetValue(ValHangul) as string ?? "sin3-p2");
        Select(LatinList, key?.GetValue(ValLatin) as string ?? "us-qwerty");
        _storedToggle = (key?.GetValue(ValToggle) as string) ?? "";
        var store = ParseSingle(_storedToggle);
        _storedHasToggle = _storedToggle.Trim().Length > 0;
        if (store is null)
        {
            ToggleKeyLabel.Text = "설정 없음 (물리 한/영 키)";
        }
        else
        {
            _capturedVk = store.Value.vk;
            _capturedMods = store.Value.mods;
            ToggleKeyLabel.Text = Describe(store.Value.vk, store.Value.mods)
                + $" (v1:{store.Value.vk}:{store.Value.mods})";
        }
        /* The Hanja/candidate key row (issue #67): same grammar; empty or
         * unparseable means the adapter default (표시는 규칙대로: 설정 없음).
         * The default IS the physical key, so the row shows what the
         * adapter will do either way. */
        _storedHanja = (key?.GetValue(ValHanja) as string) ?? "";
        _restoringCommit = true;
        CommitList.SelectedIndex = ((key?.GetValue(ValCommit) as string) == "syllable") ? 1 : 0;
        _restoringCommit = false;
        var hanja = ParseSingle(_storedHanja);
        _storedHasHanja = _storedHanja.Trim().Length > 0;
        if (hanja is null)
        {
            HanjaKeyLabel.Text = "설정 없음 (물리 한자 키)";
        }
        else
        {
            HanjaKeyLabel.Text = Describe(hanja.Value.vk, hanja.Value.mods)
                + $" (v1:{hanja.Value.vk}:{hanja.Value.mods})";
        }
        StatusText.Text = "";
        RestoreExtended();
    }

    static void Select(ListView list, string id)
    {
        for (int i = 0; i < list.Items.Count; i++)
            if (((SlotRow)list.Items[i]).Id == id)
                { list.SelectedIndex = i; return; }
        list.SelectedIndex = -1; // unknown stored id: no selection, not an error
    }

    // ---- #498/FE26 extended rows (TSF15 parity, HostState read-back) ----
    void BuildExtendedRows()
    {
        int row = 11;
        void AddRow(string label, FrameworkElement control)
        {
            RootGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var text = new TextBlock { Text = label, FontSize = 12, VerticalAlignment = VerticalAlignment.Center };
            Grid.SetRow(text, row);
            Grid.SetColumn(text, 0);
            Grid.SetRow(control, row);
            Grid.SetColumn(control, 1);
            RootGrid.Children.Add(text);
            RootGrid.Children.Add(control);
            row++;
        }
        _autoswitchRow = new ToggleSwitch { Header = "자동 한/영 전환", Margin = new Thickness(0), MinWidth = 0 };
        AddRow("자동 한/영 전환", _autoswitchRow);
        ComboBox MakeModCombo()
        {
            var c = new ComboBox { MinWidth = 150, FontSize = 13 };
            foreach (var l in SpecialModLabels) c.Items.Add(l);
            c.SelectedIndex = 0;
            return c;
        }
        _specialAutoRow = MakeModCombo();
        AddRow("자동 전환 수정자", _specialAutoRow);
        _specialVoiceRow = MakeModCombo();
        AddRow("음성 입력 수정자", _specialVoiceRow);
        _candShownBox = new TextBox { Width = 80 };
        AddRow("후보 표시 개수 (1..8)", _candShownBox);
        _candListBox = new TextBox { Width = 80 };
        AddRow("후보 목록 상한 (0=자동, 1..16)", _candListBox);
        _candExactBox = new CheckBox { Content = "입력 원문 후보 표시" };
        AddRow("입력 원문 후보 표시", _candExactBox);
        _candMarginBox = new TextBox { Width = 120 };
        AddRow("후보 최소 마진 (ms)", _candMarginBox);
        _candDist0Box = new CheckBox { Content = "거리 0 가드" };
        AddRow("거리 0 가드", _candDist0Box);
        _candSuppressBox = new CheckBox { Content = "유효 후보 억제 가드" };
        AddRow("유효 후보 억제 가드", _candSuppressBox);
        _candRadiusBox = new CheckBox { Content = "편집 반경 1" };
        AddRow("편집 반경 1", _candRadiusBox);
        _selectKeysBox = new TextBox { Width = 220 };
        AddRow("후보 선택 키 (F1,F2,,,,,,)", _selectKeysBox);
        _suggestionRow = new CheckBox { Content = "제안 기록 (HUNMIN_SUGGESTION_RECORD=ON 빌드)" };
        AddRow("제안 기록", _suggestionRow);
        _suggestionResetButton = new Button { Content = "제안 기록 초기화" };
        _suggestionResetButton.Click += (_, _) => ResetSuggestionRecord();
        AddRow("제안 기록 초기화", _suggestionResetButton);
        var resetButton = new Button { Content = "기본값으로 되돌리기" };
        resetButton.Click += (_, _) => ResetAllDefaults();
        AddRow("초기화", resetButton);
        _hostStateText = new TextBlock { TextWrapping = TextWrapping.Wrap, Foreground = new SolidColorBrush(Microsoft.UI.Colors.Gray), FontSize = 11 };
        AddRow("상태", _hostStateText);
    }

    static string ReadStoreString(RegistryKey? k, string name, string def)
    {
        var v = k?.GetValue(name);
        if (v is string s) return s;
        if (v is int i) return i.ToString();
        return def;
    }

    static int ReadStoreInt(RegistryKey? k, string name, int def)
    {
        var v = k?.GetValue(name);
        if (v is int i) return i;
        if (v is string s && int.TryParse(s, out var parsed)) return parsed;
        return def;
    }

    static string ModsName(int mods) => mods switch
    {
        1 => "ctrl",
        2 => "alt",
        8 => "shift",
        3 => "ctrl+alt",
        4 => "super",
        _ => "",
    };

    static int SpecialStoredMods(string store, int fn)
    {
        foreach (var part in store.Split(';'))
        {
            var bits = part.Trim().Split(':');
            if (bits.Length == 3 && bits[0] == "v1"
                && int.TryParse(bits[1], out var f) && f == fn
                && int.TryParse(bits[2], out var m))
                return m;
        }
        return 0;
    }

    static string SpecialModsEncode(string store, int fn, int mods)
    {
        var map = new SortedDictionary<int, int>();
        foreach (var part in store.Split(';'))
        {
            var bits = part.Trim().Split(':');
            if (bits.Length == 3 && bits[0] == "v1"
                && int.TryParse(bits[1], out var f) && int.TryParse(bits[2], out var m))
                map[f] = m;
        }
        if (mods == 0) map.Remove(fn); else map[fn] = mods;
        return string.Join(";", map.Select(kv => $"v1:{kv.Key}:{kv.Value}"));
    }

    void RestoreExtended()
    {
        using var key = Registry.CurrentUser.OpenSubKey(RegRoot);
        string Get(string name, string def) => ReadStoreString(key, name, def);
        _autoswitchRow!.IsOn = ReadStoreInt(key, ValAutoSwitch, 0) == 1;
        var special = Get(ValSpecialMods, "");
        int PickMod(int fn)
        {
            var mods = SpecialStoredMods(special, fn);
            for (int i = 1; i < SpecialModNames.Length; i++)
                if (SpecialModNames[i] == ModsName(mods)) return i;
            return 0;
        }
        _specialAutoRow!.SelectedIndex = PickMod(2);
        _specialVoiceRow!.SelectedIndex = PickMod(1);
        _candShownBox!.Text = ReadStoreInt(key, ValCandShown, 2).ToString();
        _candListBox!.Text = ReadStoreInt(key, ValCandList, 0).ToString();
        _candExactBox!.IsChecked = ReadStoreInt(key, ValCandExact, 0) == 1;
        _candMarginBox!.Text = ReadStoreInt(key, ValCandMargin, 0).ToString();
        _candDist0Box!.IsChecked = ReadStoreInt(key, ValCandDist0, 1) == 1;
        _candSuppressBox!.IsChecked = ReadStoreInt(key, ValCandSuppress, 0) == 1;
        _candRadiusBox!.IsChecked = ReadStoreInt(key, ValCandRadius, 1) == 1;
        _selectKeysBox!.Text = Get(ValSelectKeys, "F1,F2,,,,,,");
        _suggestionRow!.IsChecked = ReadStoreInt(key, ValSuggestion, 0) == 1;
        _loadedValues.Clear();
        _loadedValues["HangulLayout"] = ((HangulList.SelectedItem as SlotRow)?.Id) ?? "sin3-p2";
        _loadedValues["LatinLayout"] = ((LatinList.SelectedItem as SlotRow)?.Id) ?? "us-qwerty";
        _loadedValues[ValToggle] = _storedToggle;
        _loadedValues[ValHanja] = _storedHanja;
        _loadedValues[ValCommit] = Get(ValCommit, "word");
        _loadedValues[ValAutoSwitch] = (ReadStoreInt(key, ValAutoSwitch, 0) == 1) ? "1" : "0";
        _loadedValues[ValSpecialMods] = special;
        _loadedValues[ValCandShown] = ReadStoreInt(key, ValCandShown, 2).ToString();
        _loadedValues[ValCandList] = ReadStoreInt(key, ValCandList, 0).ToString();
        _loadedValues[ValCandExact] = (ReadStoreInt(key, ValCandExact, 0) == 1) ? "1" : "0";
        _loadedValues[ValCandMargin] = ReadStoreInt(key, ValCandMargin, 0).ToString();
        _loadedValues[ValCandDist0] = (ReadStoreInt(key, ValCandDist0, 1) == 1) ? "1" : "0";
        _loadedValues[ValCandSuppress] = (ReadStoreInt(key, ValCandSuppress, 0) == 1) ? "1" : "0";
        _loadedValues[ValCandRadius] = (ReadStoreInt(key, ValCandRadius, 1) == 1) ? "1" : "0";
        _loadedValues[ValSelectKeys] = Get(ValSelectKeys, "F1,F2,,,,,,");
        _loadedValues[ValSuggestion] = (ReadStoreInt(key, ValSuggestion, 0) == 1) ? "1" : "0";
        RefreshHostStateText();
    }

    void RefreshHostStateText()
    {
        if (_hostStateText == null) return;
        try
        {
            using var root = Registry.CurrentUser.OpenSubKey(RegRoot);
            int storedRev = ReadStoreInt(root, ValRevision, 0);
            var states = new List<(bool live, int rev, string effective, string status, string reason, string source)>();
            using var hs = root?.OpenSubKey("HostState");
            if (hs != null)
            {
                foreach (var pidName in hs.GetSubKeyNames())
                {
                    if (!int.TryParse(pidName, out var pid)) continue;
                    using var child = hs.OpenSubKey(pidName);
                    if (child == null) continue;
                    if (ReadStoreInt(child, "SchemaVersion", 0) != 1) continue;
                    bool live = false;
                    try
                    {
                        using var proc = Process.GetProcessById(pid);
                        var startMs = (long)(proc.StartTime.ToUniversalTime() - DateTime.UnixEpoch).TotalMilliseconds;
                        var pubStart = Convert.ToInt64(child.GetValue("ProcessStartTime") ?? 0L);
                        live = Math.Abs(startMs - pubStart) <= 2000;
                    }
                    catch { live = false; }
                    if (!live) continue;
                    states.Add((true, ReadStoreInt(child, "ConfigRevision", 0),
                        ReadStoreString(child, "Effective.autoswitch", ""),
                        ReadStoreString(child, "Status.autoswitch", "0"),
                        ReadStoreString(child, "Reason.autoswitch", ""),
                        ReadStoreString(child, "Source.autoswitch", "0")));
                }
            }
            if (states.Count == 0)
                _hostStateText.Text = "저장됨 (실행 중인 TSF 호스트 없음 — 확인 대기)";
            else if (states.Select(x => x.effective).Distinct().Count() > 1)
                _hostStateText.Text = "unknown-host-state: 실행 중인 호스트들의 상태가 다릅니다";
            else if (states.Any(x => x.rev < storedRev))
                _hostStateText.Text = $"저장됨 (다음 활성화에 적용 대기, 저장 revision {storedRev}, 적용 {states.Min(x => x.rev)})";
            else
                _hostStateText.Text = $"실행 중: revision {states.Min(x => x.rev)} / 저장 {storedRev}";
        }
        catch
        {
            _hostStateText.Text = "저장됨 (호스트 상태를 읽을 수 없음)";
        }
    }

    void ResetSuggestionRecord()
    {
        WriteStoreChanges(new Dictionary<string, string?>
        {
            [ValSuggestionReset] = "dword:1",
        }, dword: true);
    }

    void ResetAllDefaults()
    {
        WriteStoreChanges(new Dictionary<string, string?>
        {
            [ValHangul] = "sin3-p2",
            [ValLatin] = "us-qwerty",
            [ValCommit] = "word",
            [ValAutoSwitch] = "0",
            [ValSpecialMods] = "",
            [ValCandShown] = "2",
            [ValCandList] = "0",
            [ValCandExact] = "0",
            [ValCandMargin] = "0",
            [ValCandDist0] = "1",
            [ValCandSuppress] = "0",
            [ValCandRadius] = "1",
            [ValSelectKeys] = "F1,F2,,,,,,",
            [ValSuggestion] = "0",
        }, dword: false);
        Restore();
    }

    void WriteStoreChanges(Dictionary<string, string?> changes, bool dword)
    {
        using var mutex = new Mutex(false, "Local\\HunminTsfConfigWrite");
        bool locked = false;
        try
        {
            locked = mutex.WaitOne(5000);
            if (!locked) { StatusText.Text = "저장하지 못했습니다."; return; }
            using var key = Registry.CurrentUser.CreateSubKey(RegRoot);
            var old = new Dictionary<string, object?>();
            foreach (var name in changes.Keys) old[name] = key.GetValue(name);
            try
            {
                foreach (var kv in changes)
                {
                    if (string.Equals(kv.Key, ValSuggestionReset, StringComparison.Ordinal))
                    {
                        int nonce = Convert.ToInt32(key.GetValue(ValSuggestionReset) ?? 0);
                        key.SetValue(ValSuggestionReset, nonce + 1, RegistryValueKind.DWord);
                    }
                    else if (dword || kv.Key == ValAutoSwitch || kv.Key.StartsWith("Candidate") && kv.Key != ValSelectKeys)
                    {
                        if (int.TryParse(kv.Value ?? "0", out var iv))
                            key.SetValue(kv.Key, iv, RegistryValueKind.DWord);
                    }
                    else if (string.IsNullOrEmpty(kv.Value))
                        key.DeleteValue(kv.Key, false);
                    else
                        key.SetValue(kv.Key, kv.Value!, RegistryValueKind.String);
                }
                int rev = ReadStoreInt(key, ValRevision, 0);
                key.SetValue(ValRevision, rev + 1, RegistryValueKind.DWord);
                StatusText.Text = "저장했습니다 (다음 활성화 시 적용).";
                RefreshHostStateText();
            }
            catch
            {
                foreach (var kv in old)
                {
                    try
                    {
                        if (kv.Value == null) key.DeleteValue(kv.Key, false);
                        else key.SetValue(kv.Key, kv.Value);
                    }
                    catch { }
                }
                StatusText.Text = "저장하지 못했습니다.";
            }
        }
        finally
        {
            if (locked) mutex.ReleaseMutex();
        }
    }

    // ---- apply: the config.h contract write, now four values ----
    void Apply_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var changes = new Dictionary<string, string?>();
            void AddIfChanged(string name, string? value)
            {
                var loaded = _loadedValues.TryGetValue(name, out var lv) ? lv : "";
                if (!string.Equals(loaded ?? "", value ?? "", StringComparison.Ordinal))
                    changes[name] = value;
            }
            AddIfChanged(ValHangul, ((HangulList.SelectedItem as SlotRow)?.Id) ?? "");
            AddIfChanged(ValLatin, ((LatinList.SelectedItem as SlotRow)?.Id) ?? "");
            if (_capturedVk >= 0) AddIfChanged(ValToggle, $"v1:{_capturedVk}:{_capturedMods}");
            else if (_uncaptured || !_storedHasToggle) AddIfChanged(ValToggle, "");
            if (_hanjaCaptured) AddIfChanged(ValHanja, $"v1:{_hanjaVk}:{_hanjaMods}");
            else if (!_storedHasHanja) AddIfChanged(ValHanja, "");
            var commit = (CommitList.SelectedItem as ComboBoxItem)?.Tag as string ?? "word";
            AddIfChanged(ValCommit, commit);
            AddIfChanged(ValAutoSwitch, _autoswitchRow?.IsOn == true ? "1" : "0");
            var autoMods = SpecialModNames[Math.Max(0, _specialAutoRow?.SelectedIndex ?? 0)];
            var voiceMods = SpecialModNames[Math.Max(0, _specialVoiceRow?.SelectedIndex ?? 0)];
            int Encode(string name) => name switch
            {
                "ctrl" => 1, "alt" => 2, "shift" => 8, "ctrl+alt" => 3, "super" => 4, _ => 0,
            };
            var oldSpecial = _loadedValues.TryGetValue(ValSpecialMods, out var osp) ? osp ?? "" : "";
            var newSpecial = SpecialModsEncode(SpecialModsEncode(oldSpecial, 2, Encode(autoMods)), 1, Encode(voiceMods));
            if (oldSpecial != newSpecial) changes[ValSpecialMods] = newSpecial;
            if (int.TryParse(_candShownBox?.Text, out var shown)) { var v = Math.Min(8, Math.Max(1, shown)); AddIfChanged(ValCandShown, v.ToString()); }
            if (int.TryParse(_candListBox?.Text, out var lm)) { var v = Math.Min(16, Math.Max(0, lm)); AddIfChanged(ValCandList, v.ToString()); }
            AddIfChanged(ValCandExact, _candExactBox?.IsChecked == true ? "1" : "0");
            if (int.TryParse(_candMarginBox?.Text, out var margin)) { var v = Math.Max(0, margin); AddIfChanged(ValCandMargin, v.ToString()); }
            AddIfChanged(ValCandDist0, _candDist0Box?.IsChecked == true ? "1" : "0");
            AddIfChanged(ValCandSuppress, _candSuppressBox?.IsChecked == true ? "1" : "0");
            AddIfChanged(ValCandRadius, _candRadiusBox?.IsChecked == true ? "1" : "0");
            AddIfChanged(ValSelectKeys, _selectKeysBox?.Text ?? "");
            AddIfChanged(ValSuggestion, _suggestionRow?.IsChecked == true ? "1" : "0");
            /* Dependency guard: syllable commit normalises autoswitch off; the
             * generated candidate key list must validate canonical grammar. */
            if (commit == "syllable" && _autoswitchRow?.IsOn == true)
                changes[ValAutoSwitch] = "0";
            var keys = _selectKeysBox?.Text ?? "";
            if (keys.Length > 0 && !KeysCanonical(keys))
            {
                StatusText.Text = "후보 선택 키 형식이 올바르지 않습니다.";
                return;
            }
            if (changes.Count > 0) WriteStoreChanges(changes, dword: false);
            else StatusText.Text = "변경된 설정이 없습니다.";
        }
        catch
        {
            StatusText.Text = "저장하지 못했습니다.";
        }
    }

    static bool KeysCanonical(string text)
    {
        if (text.Length > 103) return false;
        var parts = text.Split(',');
        if (parts.Length != 8) return false;
        var seen = new HashSet<string>();
        foreach (var p in parts)
        {
            if (p.Length == 0) continue;
            var tok = p;
            if (tok.StartsWith("Shift+")) tok = tok.Substring(6);
            if (tok.Length == 0) return false;
            bool ok = (tok.Length >= 2 && tok[0] == 'F' && int.TryParse(tok.Substring(1), out var fn) && fn >= 1 && fn <= 12 && !tok.StartsWith("F0"));
            if (!ok && tok.Length == 6 && tok.StartsWith("U+"))
            {
                ok = int.TryParse(tok.Substring(2), System.Globalization.NumberStyles.HexNumber, null, out var code);
            }
            if (!ok) return false;
            if (!seen.Add(p)) return false;
        }
        return true;
    }

    /* OK (steering 2026-10-20): the dialog idiom — one click saves and
     * closes. The same Apply_Click runs, then the window closes. */
    void Ok_Click(object sender, RoutedEventArgs e)
    {
        Apply_Click(sender, e);
        Close();
    }

    string _storedToggle = "";
    bool _storedHasToggle = false;
    /* The Hanja row's own capture state (issue #67): separate from the
     * toggle's, so applying one never rewrites the other's store value. */
    int _hanjaVk = -1;
    int _hanjaMods = 0;
    bool _hanjaCaptured = false;
    string _storedHanja = "";
    bool _storedHasHanja = false;
    void CommitList_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_restoringCommit) return;
        string tag = (CommitList.SelectedItem as ComboBoxItem)?.Tag as string ?? "word";
        using var key = Registry.CurrentUser.CreateSubKey(RegRoot);
        if (key != null) Set(key, ValCommit, tag);
    }

    void Set(RegistryKey key, string name, string value)
    {
        if (value.Length > 0)
            key.SetValue(name, value, RegistryValueKind.String);
        else
            key.DeleteValue(name, false);
    }
}
