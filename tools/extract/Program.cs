// inksplash2-extract --keys <prod.keys> [--title-keys <title.keys>] --out <output folder> <file>...
// inksplash2-extract --keys <prod.keys> [--title-keys <title.keys>] --check <file>...
// inksplash2-extract --keys <prod.keys> [--title-keys <title.keys>] --dlc <base title id | 0> --out <output folder> <file>...
// inksplash2-extract <game folder> <output folder>          (older form: prod.keys and the .nsp / .xci files of a folder)
//
// Reads the player's own dump: prod.keys (and title.keys if given) plus the Splatoon 2 files (base game as .nsp or .xci,
// update, DLC as .nsp), and writes what the Inksplash2 build needs:
//   <output>/exefs/{main,sdk,rtld,main.npdm}   code of the newest program (the update when present)
//   <output>/romfs/...                         RomFS with the update applied (LibHac indirect storage)
//   <output>/aoc/<title id>/romfs/...          one folder per DLC
//   <output>/info.txt                          title ids, versions and the main module build id
// --check only reads what each file holds, one line per title (for the installer's checks):
//   @@file <tab> <path> <tab> base|update|dlc|other|error <tab> <title id> <tab> <version (u32)> <tab> <message>
// --dlc writes only the add-on contents (<output>/aoc/...), without the base game: a DLC added to an install that has
// none (the launcher's settings). They must be those of this base game (0: of Splatoon 2, any region); one file that has
// none stops it before anything is written. One "@@dlc <tab> <title id>" line for each.
// During the extraction, "@@progress <done> <total>" lines (bytes) for the installer's progress bar.
// No key material is printed or written.

using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Path = System.IO.Path;
using LibHac.Common;
using LibHac.Common.Keys;
using LibHac.Fs;
using LibHac.Fs.Fsa;
using LibHac.FsSystem;
using LibHac.Spl;
using LibHac.Tools.Es;
using LibHac.Tools.Fs;
using LibHac.Tools.FsSystem;
using LibHac.Tools.FsSystem.NcaUtils;
using LibHac.Ncm;
using LibHac.Tools.Ncm;

static class Extract {
    class Content { public Nca Nca; public string Source; public string Name; }

    // messages in the launcher's language (INKSPLASH_UI_LANG, the game's language codes; without it French, as before):
    // fr, en, de, it, es, nl, ru, ja
    static readonly Dictionary<string, string[]> Msg = new() {
        ["keys_dir"] = new[] { "erreur : prod.keys introuvable dans {0} (les clés de TA console)", "error: prod.keys not found in {0} (YOUR console's keys)", "Fehler: prod.keys nicht in {0} gefunden (die Schlüssel DEINER Konsole)", "errore: prod.keys non trovato in {0} (le chiavi della TUA console)", "error: no se encuentra prod.keys en {0} (las claves de TU consola)", "fout: prod.keys niet gevonden in {0} (de sleutels van JOUW console)", "ошибка: prod.keys не найден в {0} (ключи ТВОЕЙ консоли)", "エラー：{0} に prod.keys がありません（あなたの本体の鍵）" },
        ["no_files"] = new[] { "erreur : aucun fichier .nsp ou .xci dans {0}", "error: no .nsp or .xci file in {0}", "Fehler: keine .nsp- oder .xci-Datei in {0}", "errore: nessun file .nsp o .xci in {0}", "error: ningún archivo .nsp o .xci en {0}", "fout: geen .nsp- of .xci-bestand in {0}", "ошибка: нет файлов .nsp или .xci в {0}", "エラー：{0} に .nsp / .xci ファイルがありません" },
        ["keys_file"] = new[] { "fichier de clés introuvable : {0}", "keys file not found: {0}", "Schlüsseldatei nicht gefunden: {0}", "file delle chiavi non trovato: {0}", "archivo de claves no encontrado: {0}", "sleutelbestand niet gevonden: {0}", "файл ключей не найден: {0}", "鍵ファイルが見つかりません：{0}" },
        ["error"] = new[] { "erreur : {0}", "error: {0}", "Fehler: {0}", "errore: {0}", "error: {0}", "fout: {0}", "ошибка: {0}", "エラー：{0}" },
        ["no_file"] = new[] { "fichier introuvable : {0}", "file not found: {0}", "Datei nicht gefunden: {0}", "file non trovato: {0}", "archivo no encontrado: {0}", "bestand niet gevonden: {0}", "файл не найден: {0}", "ファイルが見つかりません：{0}" },
        ["no_content"] = new[] { "aucun contenu reconnu dans ce fichier", "no known content in this file", "kein bekannter Inhalt in dieser Datei", "nessun contenuto riconosciuto in questo file", "ningún contenido reconocido en este archivo", "geen bekende inhoud in dit bestand", "в этом файле нет известного содержимого", "このファイルに認識できる内容がありません" },
        ["bad_keys"] = new[] { "clés manquantes ou incorrectes (prod.keys de ta console ?) : {0}", "missing or wrong keys (your console's prod.keys?): {0}", "fehlende oder falsche Schlüssel (prod.keys deiner Konsole?): {0}", "chiavi mancanti o errate (prod.keys della tua console?): {0}", "claves que faltan o incorrectas (¿prod.keys de tu consola?): {0}", "ontbrekende of verkeerde sleutels (prod.keys van je console?): {0}", "ключей нет или они неверны (prod.keys твоей консоли?): {0}", "鍵がないか正しくありません（本体の prod.keys？）：{0}" },
        ["no_base"] = new[] { "jeu de base introuvable (NSP ou XCI du jeu Splatoon 2)", "base game not found (NSP or XCI of Splatoon 2)", "Basisspiel nicht gefunden (NSP oder XCI von Splatoon 2)", "gioco base non trovato (NSP o XCI di Splatoon 2)", "juego base no encontrado (NSP o XCI de Splatoon 2)", "basisgame niet gevonden (NSP of XCI van Splatoon 2)", "основная игра не найдена (NSP или XCI Splatoon 2)", "本体ゲームが見つかりません（Splatoon 2 の NSP / XCI）" },
        ["base"] = new[] { "jeu de base : {0} ({1})", "base game: {0} ({1})", "Basisspiel: {0} ({1})", "gioco base: {0} ({1})", "juego base: {0} ({1})", "basisgame: {0} ({1})", "основная игра: {0} ({1})", "本体ゲーム：{0}（{1}）" },
        ["update"] = new[] { "mise à jour : {0} ({1})", "update: {0} ({1})", "Update: {0} ({1})", "aggiornamento: {0} ({1})", "actualización: {0} ({1})", "update: {0} ({1})", "обновление: {0} ({1})", "更新データ：{0}（{1}）" },
        ["no_update"] = new[] { "attention : pas de mise à jour trouvée (la version 5.5.2 est nécessaire pour jouer en ligne)", "warning: no update found (version 5.5.2 is needed to play online)", "Achtung: kein Update gefunden (Version 5.5.2 wird zum Online-Spielen benötigt)", "attenzione: nessun aggiornamento trovato (serve la versione 5.5.2 per giocare online)", "atención: no se encontró ninguna actualización (hace falta la versión 5.5.2 para jugar en línea)", "let op: geen update gevonden (versie 5.5.2 is nodig om online te spelen)", "внимание: обновление не найдено (для игры онлайн нужна версия 5.5.2)", "注意：更新データが見つかりません（オンラインで遊ぶにはバージョン5.5.2が必要です）" },
        ["done"] = new[] { "extraction terminée", "extraction done", "Entpacken abgeschlossen", "estrazione completata", "extracción terminada", "uitpakken klaar", "извлечение завершено", "展開が完了しました" },
        ["dumped"] = new[] { "{0} : {1} fichiers, {2} Mo", "{0}: {1} files, {2} MB", "{0}: {1} Dateien, {2} MB", "{0}: {1} file, {2} MB", "{0}: {1} archivos, {2} MB", "{0}: {1} bestanden, {2} MB", "{0}: файлов: {1}, {2} МБ", "{0}：{1} ファイル、{2} MB" },
        ["xci"] = new[] { "XCI sans partition sécurisée", "XCI without a secure partition", "XCI ohne sichere Partition", "XCI senza partizione sicura", "XCI sin partición segura", "XCI zonder beveiligde partitie", "XCI без защищённого раздела", "セキュア領域のない XCI" },
        ["not_dlc"] = new[] { "{0} n'est pas un DLC de Splatoon 2", "{0} is not a Splatoon 2 DLC", "{0} ist kein DLC von Splatoon 2", "{0} non è un DLC di Splatoon 2", "{0} no es un DLC de Splatoon 2", "{0} is geen DLC van Splatoon 2", "{0} — не DLC для Splatoon 2", "{0} は Splatoon 2 のDLCではありません" },
        ["dlc_region"] = new[] { "{0} est le DLC d'une autre région que ton jeu : il ne marcherait pas avec", "{0} is the DLC of another region than your game: it would not work with it", "{0} ist der DLC einer anderen Region als dein Spiel: Er würde damit nicht funktionieren", "{0} è il DLC di una regione diversa dal tuo gioco: non funzionerebbe", "{0} es el DLC de una región distinta a la de tu juego: no funcionaría", "{0} is de DLC van een andere regio dan je game: die zou niet werken", "{0} — DLC другого региона, не твоей игры: он не будет работать", "{0} はお使いのゲームと地域が違うDLCのため、動作しません" },
        ["short_read"] = new[] { "lecture incomplète : {0}", "incomplete read: {0}", "unvollständiges Lesen: {0}", "lettura incompleta: {0}", "lectura incompleta: {0}", "onvolledig gelezen: {0}", "неполное чтение: {0}", "読み込みが不完全です：{0}" },
    };
    static readonly int Col = Array.IndexOf(new[] { "fr", "en", "de", "it", "es", "nl", "ru", "ja" },
        (Environment.GetEnvironmentVariable("INKSPLASH_UI_LANG") is string l && l.Length > 0 ? l : "fr").Split('-')[0].ToLowerInvariant()) is int c && c >= 0 ? c : 1;
    static string M(string key, params object[] args) => string.Format(Msg[key][Col], args);

    static int Main(string[] a) {
        Console.OutputEncoding = System.Text.Encoding.UTF8;
        string keys = null, titleKeys = null, outDir = null;
        bool check = false;
        string dlcOf = null;
        var files = new List<string>();
        if (a.Length == 2 && !a[0].StartsWith("--")) {   // older form: a folder
            string dir = a[0];
            keys = Path.Combine(dir, "prod.keys");
            if (File.Exists(Path.Combine(dir, "title.keys"))) titleKeys = Path.Combine(dir, "title.keys");
            if (Directory.Exists(dir))
                files = Directory.GetFiles(dir).Where(f => f.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase) ||
                                                          f.EndsWith(".xci", StringComparison.OrdinalIgnoreCase)).OrderBy(f => f).ToList();
            outDir = a[1];
            if (!File.Exists(keys)) { Console.Error.WriteLine(M("keys_dir", dir)); return 1; }
            if (files.Count == 0) { Console.Error.WriteLine(M("no_files", dir)); return 1; }
        } else {
            for (int i = 0; i < a.Length; i++) {
                switch (a[i]) {
                    case "--keys": keys = a[++i]; break;
                    case "--title-keys": titleKeys = a[++i]; break;
                    case "--out": outDir = a[++i]; break;
                    case "--check": check = true; break;
                    case "--dlc": dlcOf = a[++i]; break;
                    default: files.Add(a[i]); break;
                }
            }
            if (keys == null || files.Count == 0 || (outDir == null && !check)) {
                Console.Error.WriteLine("usage: inksplash2-extract --keys prod.keys [--title-keys title.keys] ([--dlc BASE_ID] --out DIR | --check) FILE...");
                return 2;
            }
        }
        try {
            if (!File.Exists(keys)) throw new Exception(M("keys_file", keys));
            KeySet ks = ExternalKeyReader.ReadKeyFile(keys, titleKeys != null && File.Exists(titleKeys) ? titleKeys : null);
            return check ? Check(ks, files) : dlcOf != null ? Dlc(ks, files, Convert.ToUInt64(dlcOf, 16), outDir) : Run(ks, files, outDir);
        } catch (Exception e) {
            if (dlcOf != null) {
                Console.WriteLine($"@@error {KeyError(e)}");
                return 1;
            }
            Console.Error.WriteLine(M("error", e.Message));
            return 1;
        }
    }

    // the file's content partition: the PFS0 of an .nsp, the secure partition of an .xci
    static IFileSystem OpenContainer(KeySet ks, string path, List<object> keep) {
        var local = new LocalStorage(path, FileAccess.Read);
        keep.Add(local);
        if (path.EndsWith(".xci", StringComparison.OrdinalIgnoreCase)) {
            var xci = new Xci(ks, local);
            keep.Add(xci);
            if (!xci.HasPartition(XciPartitionType.Secure)) throw new Exception(M("xci"));
            XciPartition sec = xci.OpenPartition(XciPartitionType.Secure);
            keep.Add(sec);
            return sec;
        }
        var pfs = new PartitionFileSystem();
        pfs.Initialize(local).ThrowIfFailure();
        keep.Add(pfs);
        return pfs;
    }

    static List<Content> ReadContents(KeySet ks, string path, List<object> keep) {
        IFileSystem fs = OpenContainer(ks, path, keep);
        // tickets first: their title keys decrypt the NCAs
        foreach (DirectoryEntryEx e in fs.EnumerateEntries("*.tik", SearchOptions.Default)) {
            using var f = new UniqueRef<IFile>();
            fs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            var t = new Ticket(new FileStorage(f.Get).AsStream());
            var rid = new RightsId(t.RightsId);
            if (!ks.ExternalKeySet.Contains(rid)) ks.ExternalKeySet.Add(rid, new AccessKey(t.GetTitleKey(ks))).ThrowIfFailure();
        }
        var list = new List<Content>();
        foreach (DirectoryEntryEx e in fs.EnumerateEntries("*.nca", SearchOptions.Default)) {
            var f = new UniqueRef<IFile>();
            fs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            var st = new FileStorage(f.Release());
            keep.Add(st);
            list.Add(new Content { Nca = new Nca(ks, st), Source = Path.GetFileName(path), Name = e.Name });
        }
        return list;
    }

    // --check: the titles of each file, from their content meta (type and version)
    static int Check(KeySet ks, List<string> files) {
        foreach (string path in files) {
            var keep = new List<object>();
            try {
                if (!File.Exists(path)) throw new Exception(M("no_file", path));
                var contents = ReadContents(ks, path, keep);
                string disp = DisplayVersion(contents);
                int n = 0;
                foreach (var c in contents.Where(c => c.Nca.Header.ContentType == NcaContentType.Meta)) {
                    IFileSystem meta = c.Nca.OpenFileSystem(0, IntegrityCheckLevel.None);
                    foreach (DirectoryEntryEx e in meta.EnumerateEntries("*.cnmt", SearchOptions.Default)) {
                        using var f = new UniqueRef<IFile>();
                        meta.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
                        var cnmt = new Cnmt(new FileStorage(f.Get).AsStream());
                        string kind = cnmt.Type switch {
                            ContentMetaType.Application => "base",
                            ContentMetaType.Patch => "update",
                            ContentMetaType.AddOnContent => "dlc",
                            _ => "other",
                        };
                        Console.WriteLine($"@@file\t{path}\t{kind}\t{cnmt.TitleId:X16}\t{cnmt.TitleVersion.Version}\t{(kind == "dlc" ? "" : disp)}");
                        n++;
                    }
                }
                if (n == 0) Console.WriteLine($"@@file\t{path}\terror\t\t\t{M("no_content")}");
            } catch (Exception e) {
                Console.WriteLine($"@@file\t{path}\terror\t\t\t{KeyError(e)}");
            }
            GC.KeepAlive(keep);
        }
        return 0;
    }

    static string KeyError(Exception e) {
        string msg = e.Message.Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
        string known = M("bad_keys", "");
        return msg.Contains("key", StringComparison.OrdinalIgnoreCase) && !msg.StartsWith(known) ? M("bad_keys", msg) : msg;
    }

    // the version shown to players ("5.5.2"): control.nacp's display version (0x3060, 16 bytes) of the file's control NCA
    static string DisplayVersion(List<Content> contents) {
        foreach (var c in contents.Where(c => c.Nca.Header.ContentType == NcaContentType.Control)) {
            try {
                IFileSystem fs = c.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
                using var f = new UniqueRef<IFile>();
                fs.OpenFile(ref f.Ref, "/control.nacp".ToU8Span(), OpenMode.Read).ThrowIfFailure();
                var b = new byte[16];
                f.Get.Read(out long got, 0x3060, b, ReadOption.None).ThrowIfFailure();
                int len = Array.IndexOf(b, (byte)0);
                return System.Text.Encoding.ASCII.GetString(b, 0, len < 0 ? 16 : len);
            } catch (Exception) { }
        }
        return "";
    }

    static long g_total, g_done, g_lastTick;

    static int Run(KeySet ks, List<string> files, string outDir) {
        var keep = new List<object>();   // (open files must outlive the NCAs read from them)
        var contents = new List<Content>();
        foreach (string f in files) contents.AddRange(ReadContents(ks, f, keep));

        var programs = contents.Where(c => c.Nca.Header.ContentType == NcaContentType.Program).ToList();
        Content basePrg = programs.FirstOrDefault(c => !IsPatch(c.Nca));
        Content patchPrg = programs.Where(c => IsPatch(c.Nca)).OrderByDescending(c => c.Nca.Header.TitleId).FirstOrDefault();
        if (basePrg == null) throw new Exception(M("no_base"));
        ulong baseId = basePrg.Nca.Header.TitleId;
        Console.WriteLine(M("base", $"{baseId:X16}", basePrg.Source));
        if (patchPrg != null) Console.WriteLine(M("update", $"{patchPrg.Nca.Header.TitleId:X16}", patchPrg.Source));
        else Console.WriteLine(M("no_update"));

        Directory.CreateDirectory(outDir);
        // what will be written (for the progress lines)
        Nca code = (patchPrg ?? basePrg).Nca;
        IFileSystem exefs = code.OpenFileSystem(NcaSectionType.Code, IntegrityCheckLevel.None);
        IFileSystem romfs = patchPrg != null
            ? basePrg.Nca.OpenFileSystemWithPatch(patchPrg.Nca, NcaSectionType.Data, IntegrityCheckLevel.None)
            : basePrg.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
        var dlcs = contents.Where(c => IsDlcOf(c.Nca, baseId)).ToList();
        g_total = Size(exefs) + Size(romfs);
        var dlcFs = dlcs.Select(c => c.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None)).ToList();
        foreach (var d in dlcFs) g_total += Size(d);

        Dump(exefs, Path.Combine(outDir, "exefs"), "exefs");
        Dump(romfs, Path.Combine(outDir, "romfs"), "romfs");
        var info = new List<string> { $"base={baseId:X16}" };
        if (patchPrg != null) info.Add($"update={patchPrg.Nca.Header.TitleId:X16}");
        for (int i = 0; i < dlcs.Count; i++) {
            ulong id = dlcs[i].Nca.Header.TitleId;
            Dump(dlcFs[i], Path.Combine(outDir, "aoc", $"{id:X16}", "romfs"), $"DLC {id:X16}");
            info.Add($"aoc={id:X16}");
        }
        byte[] main = File.ReadAllBytes(Path.Combine(outDir, "exefs", "main"));
        info.Add("main_build_id=" + Convert.ToHexString(main, 0x40, 0x20).ToLowerInvariant());
        File.WriteAllLines(Path.Combine(outDir, "info.txt"), info);
        Console.WriteLine($"@@progress {g_total} {g_total}");
        Console.WriteLine(M("done"));
        GC.KeepAlive(keep);
        return 0;
    }

    static readonly ulong[] Splatoon2 = { 0x0100F8F0000A2000, 0x01003BC0000A0000, 0x01003C700009C000 };   // Europe, America, Japan

    // --dlc: the add-on contents alone
    static int Dlc(KeySet ks, List<string> files, ulong baseId, string outDir) {
        var keep = new List<object>();
        var dlcs = new SortedDictionary<ulong, IFileSystem>();
        foreach (string f in files) {
            if (!File.Exists(f)) throw new Exception(M("no_file", f));
            string name = Path.GetFileName(f);
            List<Content> contents;
            try { contents = ReadContents(ks, f, keep); }
            catch (Exception e) when (e is not IOException && !e.Message.Contains("key", StringComparison.OrdinalIgnoreCase)) {
                throw new Exception($"{M("not_dlc", name)} ({e.Message})");
            }
            var any = contents.Where(c => Splatoon2.Any(b => IsDlcOf(c.Nca, b))).ToList();
            var mine = baseId == 0 ? any : contents.Where(c => IsDlcOf(c.Nca, baseId)).ToList();
            if (mine.Count == 0) throw new Exception(M(any.Count > 0 ? "dlc_region" : "not_dlc", name));
            foreach (var c in mine) {
                try {   // (its header is right: what does not open now has been decrypted with a wrong key)
                    IFileSystem fs = c.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
                    long size = Size(fs);
                    if (!dlcs.ContainsKey(c.Nca.Header.TitleId)) g_total += size;
                    dlcs[c.Nca.Header.TitleId] = fs;
                } catch (Exception e) when (e is not IOException) {
                    throw new Exception(M("bad_keys", $"{name}: {e.Message}"));
                }
            }
        }
        foreach (var d in dlcs) {
            Dump(d.Value, Path.Combine(outDir, "aoc", $"{d.Key:X16}", "romfs"), $"DLC {d.Key:X16}");
            Console.WriteLine($"@@dlc\t{d.Key:X16}");
        }
        Console.WriteLine($"@@progress {g_total} {g_total}");
        Console.WriteLine(M("done"));
        GC.KeepAlive(keep);
        return 0;
    }

    // DLC: data NCAs whose title id belongs to this game's add-on range (base & ~0x1FFF | 0x1000 ...)
    static bool IsDlcOf(Nca n, ulong baseId) =>
        (n.Header.ContentType == NcaContentType.PublicData || n.Header.ContentType == NcaContentType.Data) &&
        (n.Header.TitleId & ~0xFFFUL) == ((baseId & ~0x1FFFUL) | 0x1000UL);

    static bool IsPatch(Nca n) {
        for (int i = 0; i < 4; i++)
            if (n.Header.IsSectionEnabled(i) && n.GetFsHeader(i).IsPatchSection()) return true;
        return false;
    }

    static long Size(IFileSystem fs) {
        long t = 0;
        foreach (DirectoryEntryEx e in fs.EnumerateEntries("*", SearchOptions.RecurseSubdirectories))
            if (e.Type == DirectoryEntryType.File) t += e.Size;
        return t;
    }

    static void Dump(IFileSystem fs, string dst, string what) {
        long n = 0, bytes = 0;
        var buf = new byte[4 << 20];
        foreach (DirectoryEntryEx e in fs.EnumerateEntries("*", SearchOptions.RecurseSubdirectories)) {
            if (e.Type != DirectoryEntryType.File) continue;
            string p = Path.Combine(dst, e.FullPath.TrimStart('/'));
            Directory.CreateDirectory(Path.GetDirectoryName(p));
            using var f = new UniqueRef<IFile>();
            fs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
            f.Get.GetSize(out long size).ThrowIfFailure();
            using var o = File.Create(p);
            for (long off = 0; off < size;) {
                int want = (int)Math.Min(buf.Length, size - off);
                f.Get.Read(out long got, off, buf.AsSpan(0, want), ReadOption.None).ThrowIfFailure();
                if (got == 0) throw new Exception(M("short_read", e.FullPath));
                o.Write(buf, 0, (int)got); off += got; bytes += got; g_done += got;
                if (Environment.TickCount64 - g_lastTick > 500) {
                    g_lastTick = Environment.TickCount64;
                    Console.WriteLine($"@@progress {g_done} {g_total}");
                }
            }
            n++;
        }
        Console.WriteLine(M("dumped", what, n, bytes / 1048576));
    }
}
