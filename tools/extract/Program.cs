// inksplash2-extract <game folder> <output folder>
//
// Reads the player's own dump: prod.keys (and title.keys if present) plus the Splatoon 2 NSP files (base game, update,
// DLC) found in <game folder>, and writes what the Inksplash2 build needs:
//   <output>/exefs/{main,sdk,rtld,main.npdm}   code of the newest program (the update when present)
//   <output>/romfs/...                         RomFS with the update applied (LibHac indirect storage)
//   <output>/aoc/<title id>/romfs/...          one folder per DLC
//   <output>/info.txt                          title ids, versions and the main module build id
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

static class Extract {
    class Content { public Nca Nca; public string Source; public string Name; }

    static int Main(string[] a) {
        if (a.Length != 2) { Console.Error.WriteLine("usage: inksplash2-extract <game folder> <output folder>"); return 2; }
        Console.OutputEncoding = System.Text.Encoding.UTF8;
        try { return Run(a[0], a[1]); }
        catch (Exception e) { Console.Error.WriteLine("erreur : " + e.Message); return 1; }
    }

    static int Run(string dir, string outDir) {
        string prod = Path.Combine(dir, "prod.keys");
        if (!File.Exists(prod)) throw new Exception($"prod.keys introuvable dans {dir} (les clés de TA console)");
        string title = Path.Combine(dir, "title.keys");
        KeySet ks = ExternalKeyReader.ReadKeyFile(prod, File.Exists(title) ? title : null);

        var keep = new List<object>();   // (open files must outlive the NCAs read from them)
        var contents = new List<Content>();
        var nsps = Directory.GetFiles(dir).Where(f => f.EndsWith(".nsp", StringComparison.OrdinalIgnoreCase)).OrderBy(f => f).ToList();
        if (nsps.Count == 0) throw new Exception($"aucun fichier .nsp dans {dir}");
        foreach (string nsp in nsps) {
            var local = new LocalStorage(nsp, FileAccess.Read);
            var pfs = new PartitionFileSystem();
            pfs.Initialize(local).ThrowIfFailure();
            keep.Add(local); keep.Add(pfs);
            // tickets first: their title keys decrypt the NCAs
            foreach (DirectoryEntryEx e in pfs.EnumerateEntries("*.tik", SearchOptions.Default)) {
                using var f = new UniqueRef<IFile>();
                pfs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
                var t = new Ticket(new FileStorage(f.Get).AsStream());
                var rid = new RightsId(t.RightsId);
                if (!ks.ExternalKeySet.Contains(rid)) ks.ExternalKeySet.Add(rid, new AccessKey(t.GetTitleKey(ks))).ThrowIfFailure();
            }
            foreach (DirectoryEntryEx e in pfs.EnumerateEntries("*.nca", SearchOptions.Default)) {
                var f = new UniqueRef<IFile>();
                pfs.OpenFile(ref f.Ref, e.FullPath.ToU8Span(), OpenMode.Read).ThrowIfFailure();
                var st = new FileStorage(f.Release());
                keep.Add(st);
                contents.Add(new Content { Nca = new Nca(ks, st), Source = Path.GetFileName(nsp), Name = e.Name });
            }
        }

        var programs = contents.Where(c => c.Nca.Header.ContentType == NcaContentType.Program).ToList();
        Content basePrg = programs.FirstOrDefault(c => !IsPatch(c.Nca));
        Content patchPrg = programs.Where(c => IsPatch(c.Nca)).OrderByDescending(c => c.Nca.Header.TitleId).FirstOrDefault();
        if (basePrg == null) throw new Exception("jeu de base introuvable (NSP du jeu Splatoon 2)");
        ulong baseId = basePrg.Nca.Header.TitleId;
        Console.WriteLine($"jeu de base : {baseId:X16} ({basePrg.Source})");
        if (patchPrg != null) Console.WriteLine($"mise à jour : {patchPrg.Nca.Header.TitleId:X16} ({patchPrg.Source})");
        else Console.WriteLine("attention : pas de mise à jour trouvée (la version 5.5.2 est nécessaire pour jouer en ligne)");

        Directory.CreateDirectory(outDir);
        // exefs: the update's program NCA carries the full code
        Nca code = (patchPrg ?? basePrg).Nca;
        Dump(code.OpenFileSystem(NcaSectionType.Code, IntegrityCheckLevel.None), Path.Combine(outDir, "exefs"), "exefs");
        // romfs: base + update
        IFileSystem romfs = patchPrg != null
            ? basePrg.Nca.OpenFileSystemWithPatch(patchPrg.Nca, NcaSectionType.Data, IntegrityCheckLevel.None)
            : basePrg.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None);
        Dump(romfs, Path.Combine(outDir, "romfs"), "romfs");
        // DLC: data NCAs whose title id belongs to this game's add-on range (base & ~0x1FFF | 0x1000 ...)
        var info = new List<string> { $"base={baseId:X16}" };
        if (patchPrg != null) info.Add($"update={patchPrg.Nca.Header.TitleId:X16}");
        foreach (var c in contents.Where(c => c.Nca.Header.ContentType == NcaContentType.PublicData || c.Nca.Header.ContentType == NcaContentType.Data)) {
            ulong id = c.Nca.Header.TitleId;
            if ((id & ~0xFFFUL) != ((baseId & ~0x1FFFUL) | 0x1000UL)) continue;
            Dump(c.Nca.OpenFileSystem(NcaSectionType.Data, IntegrityCheckLevel.None), Path.Combine(outDir, "aoc", $"{id:X16}", "romfs"), $"DLC {id:X16}");
            info.Add($"aoc={id:X16}");
        }
        byte[] main = File.ReadAllBytes(Path.Combine(outDir, "exefs", "main"));
        info.Add("main_build_id=" + Convert.ToHexString(main, 0x40, 0x20).ToLowerInvariant());
        File.WriteAllLines(Path.Combine(outDir, "info.txt"), info);
        Console.WriteLine("extraction terminée");
        GC.KeepAlive(keep);
        return 0;
    }

    static bool IsPatch(Nca n) {
        for (int i = 0; i < 4; i++)
            if (n.Header.IsSectionEnabled(i) && n.GetFsHeader(i).IsPatchSection()) return true;
        return false;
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
                o.Write(buf, 0, (int)got); off += got; bytes += got;
            }
            n++;
        }
        Console.WriteLine($"{what} : {n} fichiers, {bytes / 1048576} Mo");
    }
}
