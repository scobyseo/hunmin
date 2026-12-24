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
    readonly TextBox?[] _selectRankBoxes = new TextBox?[8];
    readonly Button?[] _selectRankButtons = new Button?[8];
    readonly TextBlock?[] _selectRankLabels = new TextBlock?[8];
    TextBlock? _selectRankHint;
#if HUNMIN_SUGGESTION_RECORD
    CheckBox? _suggestionRow;
    Button? _suggestionResetButton;
#endif
    TextBlock? _hostStateText;
    TextBlock? _hostStateHeader;
    bool _loadingExtended;
    readonly Dictionary<string, string?> _loadedValues = new();
    static readonly string[] RowIds = {
        "hangul_layout", "latin_layout", "commit_unit", "autoswitch",
        "language_keys", "hanja_key", "candidate_shown_max", "candidate_max",
        "candidate_show_exact", "candidate_min_margin_milli",
        "candidate_guard_dist0", "candidate_guard_suppress_valid",
        "candidate_edit_radius", "candidate_select_keys",
        "special_autoswitch_mod", "special_voice_mod",
        "suggestion_record_enabled", "suggestion_record_reset", "reset_all",
    };
    static readonly string[] DependencyIds = {
        "autoswitch", "candidate_shown_max", "candidate_max",
        "candidate_show_exact", "candidate_min_margin_milli",
        "candidate_guard_dist0", "candidate_guard_suppress_valid",
        "candidate_edit_radius", "candidate_select_keys",
        "special_autoswitch_mod", "special_voice_mod",
        "suggestion_record_enabled", "suggestion_record_reset",
    };
    class HostRow
    {
        public string Effective = "";
        public int Status = 7;
        public string Reason = "no-live-host-state";
        public int Source = 0;
    }
    class HostSnapshot
    {
        public int Freshness = 1;
        public int StoredRevision = 0;
        public int LiveRevision = 0;
        public readonly Dictionary<string, HostRow> Rows = new();
    }
    [DllImport("hunmin-tsf-codec", CallingConvention = CallingConvention.Cdecl)]
    static extern int hunmin_candidate_select_keys_valid([MarshalAs(UnmanagedType.LPStr)] string text);
    [DllImport("hunmin-tsf-codec", CallingConvention = CallingConvention.Cdecl)]
    static extern int hunmin_config_selection_keys_conflict(
        [MarshalAs(UnmanagedType.LPStr)] string select_keys,
        int[] host_keys, int[] host_shifts, int host_count, out int host_index);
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
            else if (_captureTargetRow == 1)
                HanjaCaptureHint.Text = "";
            else if (_selectRankHint != null)
                _selectRankHint.Text = "";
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
            else if (_captureTargetRow == 1)
                HanjaCaptureHint.Text = "이 키는 IME가 가로챕니다: 다른 조합을 누르세요";
            else if (_selectRankHint != null)
                _selectRankHint.Text = "이 키는 IME가 가로챕니다: 다른 조합을 누르세요";
            return;
        }
        if (_captureTargetRow >= 2)
        {
            int rank = _captureTargetRow - 2;
            string token = CanonicalTokenFromKey((int)e.Key, ModsNow());
            if (token.Length > 0 && rank >= 0 && rank < 8 && _selectRankBoxes[rank] != null)
            {
                _selectRankBoxes[rank]!.Text = token;
                if (_selectRankHint != null) _selectRankHint.Text = "";
            }
            else if (_selectRankHint != null)
                _selectRankHint.Text = "지원하지 않는 키 조합입니다";
            _capturing = false;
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
        _candShownBox.TextChanged += (_, _) => { if (!_loadingExtended) RefreshHostStateText(); };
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
        var rankPanel = new StackPanel { Spacing = 4 };
        for (int r = 0; r < 8; r++)
        {
            var line = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
            var lab = new TextBlock { Text = $"Rank {r}", FontSize = 12, VerticalAlignment = VerticalAlignment.Center, Width = 180 };
            var box = new TextBox { Width = 100, FontSize = 12 };
            int rank = r;
            var btn = new Button { Content = "입력", FontSize = 12 };
            btn.Click += (_, _) =>
            {
                _captureTargetRow = 2 + rank;
                _capturing = true;
                if (_selectRankHint != null) _selectRankHint.Text = "키를 누르세요… (ESC 취소)";
            };
            _selectRankLabels[r] = lab;
            _selectRankBoxes[r] = box;
            _selectRankButtons[r] = btn;
            line.Children.Add(lab);
            line.Children.Add(box);
            line.Children.Add(btn);
            rankPanel.Children.Add(line);
        }
        _selectRankHint = new TextBlock { Text = "", FontSize = 11, Foreground = new SolidColorBrush(Microsoft.UI.Colors.Orange) };
        rankPanel.Children.Add(_selectRankHint);
        AddRow("후보 선택 키 (표시 순위별)", rankPanel);
#if HUNMIN_SUGGESTION_RECORD
        _suggestionRow = new CheckBox { Content = "제안 기록 (저장된 opt-in)" };
        AddRow("제안 기록", _suggestionRow);
        _suggestionResetButton = new Button { Content = "제안 기록 초기화" };
        _suggestionResetButton.Click += (_, _) => ResetSuggestionRecord();
        AddRow("제안 기록 초기화", _suggestionResetButton);
#else
        AddRow("제안 기록", new TextBlock { TextWrapping = TextWrapping.Wrap, FontSize = 12,
            Text = "이 빌드는 HUNMIN_SUGGESTION_RECORD=OFF 로 빌드되어 제안 기록 행을 제공하지 않습니다." });
#endif
        var resetButton = new Button { Content = "기본값으로 되돌리기" };
        resetButton.Click += (_, _) => ResetAllDefaults();
        AddRow("초기화", resetButton);
        _hostStateHeader = new TextBlock { TextWrapping = TextWrapping.Wrap, Foreground = new SolidColorBrush(Microsoft.UI.Colors.Gray), FontSize = 11 };
        AddRow("상태", _hostStateHeader);
        _hostStateText = new TextBlock { TextWrapping = TextWrapping.Wrap, Foreground = new SolidColorBrush(Microsoft.UI.Colors.Gray), FontSize = 10 };
        AddRow("행별 effective/status/reason/source", _hostStateText);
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
        _loadingExtended = true;
        try {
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
        var storedKeys = Get(ValSelectKeys, "F1,F2,,,,,,");
        var storedParts = storedKeys.Split(',');
        for (int r = 0; r < 8; r++)
            _selectRankBoxes[r]!.Text = r < storedParts.Length ? storedParts[r] : "";
#if HUNMIN_SUGGESTION_RECORD
        _suggestionRow!.IsChecked = ReadStoreInt(key, ValSuggestion, 0) == 1;
#endif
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
        } finally {
            _loadingExtended = false;
        }
        RefreshHostStateText();
    }

    static string StatusName(int status) => status switch
    {
        0 => "ok", 1 => "unavailable", 2 => "invalid", 3 => "refused",
        4 => "clamped", 5 => "masked", 6 => "store_failed", 7 => "unknown-host-state",
        _ => "unknown",
    };
    static int ReadRegInt(RegistryKey k, string name, int def) => ReadStoreInt(k, name, def);
    static long ReadRegQword(RegistryKey k, string name)
    {
        var v = k.GetValue(name);
        if (v is long l) return l;
        if (v is int i) return i;
        return 0;
    }
    static string ReadRegString(RegistryKey k, string name) => k.GetValue(name) as string ?? "";
    static Dictionary<string, HostRow>? ReadGeneration(RegistryKey child)
    {
        if (ReadRegInt(child, "SchemaVersion", 0) != 1) return null;
        if (ReadRegQword(child, "ProcessStartTime") == 0 || ReadRegQword(child, "PublishedAtUnixMs") == 0) return null;
        var names = child.GetValueNames();
        if (!names.Contains("ConfigRevision") || !names.Contains("DeliveryMode")) return null;
        var rows = new Dictionary<string, HostRow>();
        foreach (var id in RowIds)
        {
            if (!names.Contains($"Effective.{id}") || !names.Contains($"Status.{id}") ||
                !names.Contains($"Reason.{id}") || !names.Contains($"Source.{id}"))
                return null;
            rows[id] = new HostRow
            {
                Effective = ReadRegString(child, $"Effective.{id}"),
                Status = ReadRegInt(child, $"Status.{id}", 7),
                Reason = ReadRegString(child, $"Reason.{id}"),
                Source = ReadRegInt(child, $"Source.{id}", 0),
            };
        }
        return rows;
    }
    HostSnapshot ReadHostSnapshot()
    {
        var snap = new HostSnapshot();
        using var root = Registry.CurrentUser.OpenSubKey(RegRoot);
        if (root == null) return snap;
        snap.StoredRevision = ReadRegInt(root, ValRevision, 0);
        using var hs = root.OpenSubKey("HostState");
        if (hs == null) return snap;
        bool anyStale = false;
        var publishers = new List<(int rev, Dictionary<string, HostRow> rows)>();
        foreach (var pidName in hs.GetSubKeyNames())
        {
            if (!int.TryParse(pidName, out var pid)) continue;
            using var child = hs.OpenSubKey(pidName);
            if (child == null) { anyStale = true; continue; }
            var rows = ReadGeneration(child) ?? ReadGeneration(child);
            if (rows == null) { anyStale = true; continue; }
            bool live = false;
            try
            {
                using var proc = Process.GetProcessById(pid);
                var startMs = (long)(proc.StartTime.ToUniversalTime() - DateTime.UnixEpoch).TotalMilliseconds;
                live = Math.Abs(startMs - ReadRegQword(child, "ProcessStartTime")) <= 2000;
            }
            catch { live = false; }
            if (!live) { anyStale = true; continue; }
            publishers.Add((ReadRegInt(child, "ConfigRevision", 0), rows));
        }
        if (publishers.Count == 0)
        {
            snap.Freshness = anyStale ? 2 : 1;
            return snap;
        }
        bool disagree = false;
        var first = publishers[0];
        foreach (var p in publishers.Skip(1))
        {
            if (p.rev != first.rev) { disagree = true; break; }
            foreach (var id in RowIds)
            {
                var a = first.rows[id]; var b = p.rows[id];
                if (a.Effective != b.Effective || a.Status != b.Status ||
                    a.Reason != b.Reason || a.Source != b.Source) { disagree = true; break; }
            }
            if (disagree) break;
        }
        if (disagree) { snap.Freshness = 4; return snap; }
        snap.Freshness = snap.StoredRevision > first.rev ? 3 : 0;
        snap.LiveRevision = first.rev;
        foreach (var id in RowIds) snap.Rows[id] = first.rows[id];
        return snap;
    }
    void SetEnabled(Control? control, bool enabled, string reason)
    {
        if (control == null) return;
        control.IsEnabled = enabled;
        ToolTipService.SetToolTip(control, enabled ? null : reason);
    }
    void ApplyHostState(HostSnapshot snap)
    {
        bool live = snap.Freshness == 0 || snap.Freshness == 3;
        string noLive = snap.Freshness switch
        {
            1 => "no-live-host-state", 2 => "stale-host-state", 4 => "host-disagreement", _ => "pending",
        };
        bool StaticOk(string id, out string why)
        {
            why = "";
            if (!live) return true;
            if (!snap.Rows.TryGetValue(id, out var row)) { why = "missing-host-state"; return false; }
            bool ok = row.Status == 0 || row.Status == 4;
            if (!ok) why = $"{row.Reason} (effective={row.Effective}, status={StatusName(row.Status)})";
            return ok;
        }
        bool DepOk(string id, out string why)
        {
            why = noLive;
            if (!live || !snap.Rows.TryGetValue(id, out var row)) return false;
            bool ok = row.Status == 0 || row.Status == 4;
            why = $"{row.Reason} (effective={row.Effective}, status={StatusName(row.Status)})";
            return ok;
        }
        string w;
        SetEnabled(_autoswitchRow, DepOk("autoswitch", out w), w);
        SetEnabled(_specialAutoRow, DepOk("special_autoswitch_mod", out w), w);
        SetEnabled(_specialVoiceRow, false, live && snap.Rows.TryGetValue("special_voice_mod", out var vr)
            ? $"{vr.Reason} (effective={vr.Effective})" : noLive);
        SetEnabled(_candShownBox, DepOk("candidate_shown_max", out w), w);
        SetEnabled(_candListBox, DepOk("candidate_max", out w), w);
        SetEnabled(_candExactBox, DepOk("candidate_show_exact", out w), w);
        SetEnabled(_candMarginBox, DepOk("candidate_min_margin_milli", out w), w);
        SetEnabled(_candDist0Box, DepOk("candidate_guard_dist0", out w), w);
        SetEnabled(_candSuppressBox, DepOk("candidate_guard_suppress_valid", out w), w);
        SetEnabled(_candRadiusBox, DepOk("candidate_edit_radius", out w), w);
        bool skOk = DepOk("candidate_select_keys", out string skWhy);
        int shownEff = 2;
        if (live && snap.Rows.TryGetValue("candidate_shown_max", out var sr) && int.TryParse(sr.Effective, out var pv))
            shownEff = pv;
        else if (int.TryParse(_candShownBox?.Text, out var sv)) shownEff = sv;
        for (int r = 0; r < 8; r++)
        {
            bool ok = skOk && r < shownEff;
            string why = !skOk ? skWhy : "rank-outside-shown-max";
            SetEnabled(_selectRankBoxes[r], ok, why);
            SetEnabled(_selectRankButtons[r], ok, why);
            if (_selectRankLabels[r] != null)
                _selectRankLabels[r]!.Text = ok ? $"Rank {r}" : $"Rank {r} (disabled: {why})";
        }
#if HUNMIN_SUGGESTION_RECORD
        SetEnabled(_suggestionRow, DepOk("suggestion_record_enabled", out w), w);
        SetEnabled(_suggestionResetButton, DepOk("suggestion_record_reset", out w), w);
#endif
        SetEnabled(HangulList, StaticOk("hangul_layout", out w), w);
        SetEnabled(LatinList, StaticOk("latin_layout", out w), w);
        SetEnabled(CommitList, StaticOk("commit_unit", out w), w);
        SetEnabled(HanjaKeyChangeBtn, StaticOk("hanja_key", out w), w);
        SetEnabled(ToggleKeyChangeBtn, StaticOk("language_keys", out w), w);
    }
    void RefreshHostStateText()
    {
        if (_hostStateText == null) return;
        HostSnapshot snap;
        try { snap = ReadHostSnapshot(); }
        catch { snap = new HostSnapshot { Freshness = 2 }; }
        ApplyHostState(snap);
        if (_hostStateHeader != null)
        {
            _hostStateHeader.Text = snap.Freshness switch
            {
                0 => $"Live TSF host state (ConfigRevision {snap.LiveRevision}, stored {snap.StoredRevision})",
                3 => $"Pending apply: stored revision {snap.StoredRevision} newer than live revision {snap.LiveRevision}",
                2 => "Stale host state: stored preferences are saved/unconfirmed, not active",
                4 => "unknown-host-state: live TSF publishers disagree across rows/revisions",
                _ => "No live TSF host state: stored preferences are saved/unconfirmed, not active",
            };
        }
        bool live = snap.Freshness == 0 || snap.Freshness == 3;
        var lines = new List<string>();
        foreach (var id in RowIds)
        {
            if (live && snap.Rows.TryGetValue(id, out var row))
                lines.Add($"{id}: effective={row.Effective} status={StatusName(row.Status)} reason={row.Reason} source={row.Source}");
            else if (!live)
            {
                bool dep = DependencyIds.Contains(id);
                string reason = dep ? (snap.Freshness switch { 1 => "no-live-host-state", 2 => "stale-host-state", 4 => "host-disagreement", _ => "no-live-host-state" }) : "saved-unconfirmed";
                lines.Add($"{id}: stored-saved-unconfirmed status={(dep ? "unknown-host-state" : "unconfirmed")} reason={reason} source=registry");
            }
        }
        _hostStateText.Text = string.Join("\n", lines);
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
        var changes = new Dictionary<string, string?>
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
        };
#if HUNMIN_SUGGESTION_RECORD
        changes[ValSuggestion] = "0";
#endif
        WriteStoreChanges(changes, dword: false);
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

    static string CanonicalTokenFromKey(int vk, int mods)
    {
        if ((mods & ~1) != 0) return "";
        bool shift = (mods & 1) != 0;
        if (vk >= 0x70 && vk <= 0x7B) return $"{(shift ? "Shift+" : "")}F{vk - 0x70 + 1}";
        int baseCode = vk >= 'A' && vk <= 'Z' ? vk + ('a' - 'A') : vk;
        if (!((baseCode >= 'a' && baseCode <= 'z') || (baseCode >= '0' && baseCode <= '9') || baseCode == 0x20))
        {
            baseCode = vk switch
            {
                0xBA => ';', 0xBB => '=', 0xBC => ',', 0xBD => '-', 0xBE => '.',
                0xBF => '/', 0xC0 => '`', 0xDB => '[', 0xDC => '\\', 0xDD => ']', 0xDE => '\'',
                _ => 0,
            };
        }
        bool ok = (baseCode >= 'a' && baseCode <= 'z') || (baseCode >= '0' && baseCode <= '9') ||
                  baseCode == 0x20 || "`-=[]\\;',./".Contains((char)Math.Max(0, baseCode));
        if (!ok || baseCode <= 0) return "";
        return $"{(shift ? "Shift+" : "")}U+{baseCode:X4}";
    }

    static (int key, int shift) CanonicalForV1(string binding)
    {
        var parts = ParseSingle(binding);
        if (parts is null) return (0, 0);
        int vk = parts.Value.vk, mods = parts.Value.mods;
        int shift = (mods & 1) != 0 ? 1 : 0;
        if ((mods & ~1) != 0) return (0, 0);
        if (vk >= 0x70 && vk <= 0x7B) return (0x100 + 9 + (vk - 0x70), shift);
        if (vk >= 'A' && vk <= 'Z') return (vk + ('a' - 'A'), shift);
        if ((vk >= 'a' && vk <= 'z') || (vk >= '0' && vk <= '9') || vk == 0x20) return (vk, shift);
        int b = vk switch
        {
            0xBA => ';', 0xBB => '=', 0xBC => ',', 0xBD => '-', 0xBE => '.',
            0xBF => '/', 0xC0 => '`', 0xDB => '[', 0xDC => '\\', 0xDD => ']', 0xDE => '\'',
            _ => 0,
        };
        return b != 0 ? (b, shift) : (0, 0);
    }

    string? SelectionConflictOwner(string selectKeys, string toggleList, string hanjaBinding)
    {
        (int[] keys, int[] shifts) Collect(string list)
        {
            var ks = new List<int>();
            var ss = new List<int>();
            foreach (var part in list.Split(';'))
            {
                var (k, s) = CanonicalForV1(part);
                if (k != 0) { ks.Add(k); ss.Add(s); }
            }
            return (ks.ToArray(), ss.ToArray());
        }
        // Shared C conflict helper compares canonical keys; the host VK mapping
        // is adapter translation only. Report the actual winning owner.
        try
        {
            var (hk, hs) = Collect(hanjaBinding);
            if (hk.Length > 0 && hunmin_config_selection_keys_conflict(selectKeys, hk, hs,
                    hk.Length, out _) >= 0)
                return "hanja_key";
            var (lk, ls) = Collect(toggleList);
            if (lk.Length > 0 && hunmin_config_selection_keys_conflict(selectKeys, lk, ls,
                    lk.Length, out _) >= 0)
                return "language_keys";
        }
        catch { return "codec-unavailable"; }
        return null;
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
            var keyTokens = new string[8];
            for (int r = 0; r < 8; r++) keyTokens[r] = (_selectRankBoxes[r]?.Text ?? "").Trim();
            var keys = string.Join(",", keyTokens);
            if (keys.Length > 0)
            {
                try
                {
                    if (hunmin_candidate_select_keys_valid(keys) == 0)
                    {
                        StatusText.Text = "후보 선택 키 형식이 올바르지 않습니다 (공유 코덱 검사).";
                        return;
                    }
                }
                catch (DllNotFoundException)
                {
                    StatusText.Text = "공유 선택 키 코덱을 불러올 수 없습니다.";
                    return;
                }
                var toggleValue = _capturedVk >= 0 ? $"v1:{_capturedVk}:{_capturedMods}" :
                    (_uncaptured || !_storedHasToggle ? "" : _storedToggle);
                var hanjaValue = _hanjaCaptured ? $"v1:{_hanjaVk}:{_hanjaMods}" :
                    (!_storedHasHanja ? "" : _storedHanja);
                var conflict = SelectionConflictOwner(keys, toggleValue, hanjaValue);
                if (conflict != null)
                {
                    StatusText.Text = $"후보 선택 키가 다른 동작({conflict})과 충돌합니다.";
                    return;
                }
            }
            AddIfChanged(ValSelectKeys, keys);
#if HUNMIN_SUGGESTION_RECORD
            AddIfChanged(ValSuggestion, _suggestionRow?.IsChecked == true ? "1" : "0");
#endif
            /* Dependency guard: syllable commit normalises autoswitch off. */
            if (commit == "syllable" && _autoswitchRow?.IsOn == true)
                changes[ValAutoSwitch] = "0";
            if (changes.Count > 0) WriteStoreChanges(changes, dword: false);
            else StatusText.Text = "변경된 설정이 없습니다.";
        }
        catch
        {
            StatusText.Text = "저장하지 못했습니다.";
        }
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
        var loaded = _loadedValues.TryGetValue(ValCommit, out var lv) ? lv ?? "word" : "word";
        if (!string.Equals(loaded, tag, StringComparison.Ordinal))
        {
            var changes = new Dictionary<string, string?> { [ValCommit] = tag };
            if (tag == "syllable")
            {
                /* Owner normalisation in the same serialized write: syllable
                 * commit cannot hold Autoswitch ON, so do not leave a stored
                 * contradictory pair while waiting for the TIP. */
                using var root = Registry.CurrentUser.OpenSubKey(RegRoot);
                if (ReadStoreInt(root, ValAutoSwitch, 0) == 1)
                {
                    changes[ValAutoSwitch] = "0";
                    if (_autoswitchRow != null) _autoswitchRow.IsOn = false;
                    _loadedValues[ValAutoSwitch] = "0";
                }
            }
            WriteStoreChanges(changes, dword: false);
            _loadedValues[ValCommit] = tag;
        }
        /* Immediate dependency refresh: syllable commit disables/normalises
         * Autoswitch and its modifier; other rows keep HostState reason. */
        RefreshHostStateText();
    }

    void Set(RegistryKey key, string name, string value)
    {
        if (value.Length > 0)
            key.SetValue(name, value, RegistryValueKind.String);
        else
            key.DeleteValue(name, false);
    }
}
