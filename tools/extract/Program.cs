// inksplash2-extract --keys <prod.keys> [--title-keys <title.keys>] --out <output folder> <file>...
// inksplash2-extract --keys <prod.keys> [--title-keys <title.keys>] --check <file>...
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

    static int Main(string[] a) {
        Console.OutputEncoding = System.Text.Encoding.UTF8;
        string keys = null, titleKeys = null, outDir = null;
        bool check = false;
        var files = new List<string>();
        if (a.Length == 2 && !a[0].StartsWith("--")) {   // older form: a folder
            string dir = a[0];
            keys = Path.Combine(dir, "prod.keys");
            if (File.Exists(Path.Combine(dir, "title.keys"))) titleKeys = Path.Combine(dir, "title.keys");
            if (Directory.Exists(dir))
                files = Directory.GetFiles(dir).Where(f => f.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase) ||
                                                          f.EndsWith(".xci", StringComparison.OrdinalIgnoreCase)).OrderBy(f => f).ToList();
            outDir = a[1];
            if (!File.Exists(keys)) { Console.Error.WriteLine($"erreur : prod.keys introuvable dans {dir} (les clés de TA console)"); return 1; }
            if (files.Count == 0) { Console.Error.WriteLine($"erreur : aucun fichier .nsp ou .xci dans {dir}"); return 1; }
        } else {
            for (int i = 0; i < a.Length; i++) {
                switch (a[i]) {
                    case "--keys": keys = a[++i]; break;
                    case "--title-keys": titleKeys = a[++i]; break;
                    case "--out": outDir = a[++i]; break;
                    case "--check": check = true; break;
                    default: files.Add(a[i]); break;
                }
            }
            if (keys == null || files.Count == 0 || (outDir == null && !check)) {
                Console.Error.WriteLine("usage: inksplash2-extract --keys prod.keys [--title-keys title.keys] (--out DIR | --check) FILE...");
                return 2;
            }
        }
        try {
            if (!File.Exists(keys)) throw new Exception($"fichier de clés introuvable : {keys}");
            KeySet ks = ExternalKeyReader.ReadKeyFile(keys, titleKeys != null && File.Exists(titleKeys) ? titleKeys : null);
            return check ? Check(ks, files) : Run(ks, files, outDir);
        } catch (Exception e) {
            Console.Error.WriteLine("erreur : " + e.Message);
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
            if (!xci.HasPartition(XciPartitionType.Secure)) throw new Exception("XCI sans partition sécurisée");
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
                if (!File.Exists(path)) throw new Exception("fichier introuvable");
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
                if (n == 0) Console.WriteLine($"@@file\t{path}\terror\t\t\taucun contenu reconnu dans ce fichier");
            } catch (Exception e) {
                string msg = e.Message.Replace('\t', ' ').Replace('\n', ' ');
                if (msg.Contains("key", StringComparison.OrdinalIgnoreCase)) msg = "clés manquantes ou incorrectes (prod.keys de ta console ?) : " + msg;
                Console.WriteLine($"@@file\t{path}\terror\t\t\t{msg}");
            }
            GC.KeepAlive(keep);
        }
        return 0;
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
        if (basePrg == null) throw new Exception("jeu de base introuvable (NSP ou XCI du jeu Splatoon 2)");
        ulong baseId = basePrg.Nca.Header.TitleId;
        Console.WriteLine($"jeu de base : {baseId:X16} ({basePrg.Source})");
        if (patchPrg != null) Console.WriteLine($"mise à jour : {patchPrg.Nca.Header.TitleId:X16} ({patchPrg.Source})");
        else Console.WriteLine("attention : pas de mise à jour trouvée (la version 5.5.2 est nécessaire pour jouer en ligne)");

        Directory.CreateDirectory(outDir);
        // what will be written (for the progress lines)
        Nca code = (patchPrg ?? basePrg).Nca;
        IFileSystem exefs = code.OpenFileSystem(NcaSectionType.Code, IntegrityCheckLevel.None);
        IFileSystem romfs = patchPrg != null
            ? basePrg.Nca.OpenFileSystemWithPatch(patchPrg.Nca, NcaSectionType.Data, IntegrityCheckLevel.None)
            : basePrg.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
        // DLC: data NCAs whose title id belongs to this game's add-on range (base & ~0x1FFF | 0x1000 ...)
        var dlcs = contents.Where(c => (c.Nca.Header.ContentType == NcaContentType.PublicData || c.Nca.Header.ContentType == NcaContentType.Data) &&
                                       (c.Nca.Header.TitleId & ~0xFFFUL) == ((baseId & ~0x1FFFUL) | 0x1000UL)).ToList();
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
        Console.WriteLine("extraction terminée");
        GC.KeepAlive(keep);
        return 0;
    }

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
                if (got == 0) throw new Exception("lecture incomplète : " + e.FullPath);
                o.Write(buf, 0, (int)got); off += got; bytes += got; g_done += got;
                if (Environment.TickCount64 - g_lastTick > 500) {
                    g_lastTick = Environment.TickCount64;
                    Console.WriteLine($"@@progress {g_done} {g_total}");
                }
            }
            n++;
        }
        Console.WriteLine($"{what} : {n} fichiers, {bytes / 1048576} Mo");
    }
}
