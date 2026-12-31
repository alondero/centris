"""What an Android app imports on its first start, checked with the app's own Java code."""
import base64
import contextlib
import dataclasses
import io
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib

import machfs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import android, android_import, build, config
from centris.package import PackageError, assert_without_original, telling_blocks
from tests import sample_programs

JAVA = os.path.join(android.APP, "java", "org", "centris")
IMPORTER_SOURCES = ("MacContainers", "OriginalImporter", "StuffItArsenic", "StuffItLzHuffman")

STUFFIT = (
    "c-pO%S5Oo97RCd?P!h<psAv$WOEC%vNRbjyq$ZF6i%3xrQRyv8FHuB<(0gyvoAi*-"
    "qKHx>O_V5I5GfjnC?SMpuTS@3@57xvGvEKr@0)MV)0y+PFtQW_00987m@m@t9vk3S@$!PuzRrHmSit{VmRGDTvDkqB8o+7!OKii3nhai6@%!bUY5eV;+kBYa"
    "05<!H(jSiVTqZAb9kcXl4$1k~g{NHT_C1YX+0(-W(KLIVU4J%{F0eJzK4QyW=e<80qEqq{$;7;i^uOBE#;<af>m-"
    "vidz;Av|A>rLv3+`cSdc!Vv$){&DB@r$oB`im#W7PvSXWmzvcCfYZ{GA<8cL()NPBe=m`8YypRs#-"
    "w_!mjRi=Gjzf?ue9+YwJYS(kAWAH!g%v)@}!@9Ct7Tl&PZR^7xM#aHYU8ZXSW7D~7ZKS1IT&Q)SkK^;0{dqupBIxo*;*ZbmF7?AIv&H@eT~BWqXYQDxVj(9o"
    "^T`2NlO)+D5btS4>^rL$2JTwE6Dm~CwtYU0P352!`}-d~erWBSYMPqaTPMx3I8Oz<AwND9^lsh&ueDWClAyjrSbP<SnD0$7)&4XwZi-kOY8ugA`LI1w;7xuc"
    "XdlwwYa&l##=z@|jBK}h5-"
    "Uo`i@2L^>qXj+*Z4}@%MboaI>2#?1O<#qBxvva6fo2NPFJF6s|F5i%OgW+r5QH@zqd@4chZ(^$7l1401DMrR#tV^tkK3&k+5&9;ICaxw`j#}vq9T&Q#WjXeu"
    "2w((-*+tWyHaUCW_|%M2eXv>s?8LCi6`PrwAc@GxW!d-w%8L8J|6mwvo!r(7|EVk7{dCYxSg^?CN^rR?MJ0iJlxQpRMl1cqEt`KGVLEtF=+1L{ZyswkXf{-"
    "7=ES_h$OMGR+DZ8Z{6O?43{H)1W6lgl4Oem03N&omsD0AE#G%IeGZG_vM5NZ%gt_@TY{K!3*)PPv+-"
    "caHnY9pY@n3x(tHCGP9DjMQg)dySqsA)x5FlI|)mhMo*$V?fo|!Emlm0{XaPFZCq^j%6OyFg<A8l^%(bEJ8pYnR<Z8dxRkB?Oh6M#)uoxHFVyGx=9w;XKj>b"
    "`n%-"
    "p8>u4JYDybJYDY9plM{&1DCu)^d`rNuU{=B#>@X@XWPt%}rPC5)cFc1@^>hS~KJ$IEgabtHp?9&YfJe*O_91QzJ`I&~;z8c2z0xG^#)I|tnGIDyFXF25dQ4S"
    "0*_KbZgg+*0dRyX(3L91~YQwr^HP5&^olhae$&5b-j%{9()+-6ECY^&m!v+0|uvm88O0-3Jw*AM~(x+-"
    "q9o7?U%i$4spq!PP@c>!Ez{+^;vUbme8&5M9Ke4vNdVEXTFH_Dv+<$oCAgY17cKrk>sJeLYmU1DzNk(h?m+4tuSdh&(Y<<4e`&y6JV3Mq3bEb8?{YYEDohs;"
    "I00fOy-?-pP^uqi+~0i^KiLWFD`8{UW4A=(LG@d5e#sA`JB%V9~Rj}rGkVBfGL{t%rG@x(u&tf%<P;Sz$&QPtQ5DNG0PbX#gKDp8FA*s26FAFu-"
    "=A^<=(9*7!OVxi7MHZY$iM|7g-"
    "WgHLhMM&l|hZi_7RGU3A`Zo#P7>GJgY6ZGPH<nKegwIrPBFFG*@Z}P`7s;_u1lxm1E&(xPyc&1%Q^OQ7lX%S|F{v^ZMaFR#d9$1Eju)9EXal40CzKoq@ao|7"
    "8tW#<!FVms_*^x=`GGhMXnse)_WWQ%Hvsp51I&L0N#IH<){Etbn|5$KNtQH8I)frYvKns<Cc(|R*dN6lg=4Ca?L28!merVQ(@s!awzAu36^g`{N5rm;R-"
    "1LRJ&b|~op&7~aHo_ZbI!YsbR3CIKWp3II!xrvX?3SIxKX-"
    "*kK<2i_<R{^2WQmTk$l!hIyn>aHG^qihDp$Zu8=+28U<m2_40MTCF<xW>Vg$@@q<D+b$$JuJzbps)vpF~C^G<no&QiGg^StTzkE&WOXOZcZ76IKb*%NcfJi&"
    "G0^UGq<*RT#SrxX5*);_jizK@r---AM7ZkjHgWUEx%WNLzk^O0|K`U5&nv|yo`@A$}+|y-q{aK%4^H=p?E1!@>L5>3r8jD$|VXVJKZ(PMl{UK+>9a8Mf-xml"
    "<`D`(AtGgfS@j`s<X3LkFKRquxs#W7(o;IxWZNpesLv>qJSl1MT$IWFH@XWDdMJP6QiiR0{ee_~aWP=W5f18V6_ZfIUqEK=!0{KVbk5|Z@PzZIfzpl2ij!FT"
    "kUUxH${&?IoQFQ;y(zKz1wX%+pu)d+C#6E7h6!|<}X~yO#{ytZ=H|_;s;X*%JTr$7(!2uO--xhx@xZ<fvRaRudT=>Zb?!-"
    "LhEX~;5qQQubw;0|D^{<??(@wt|A?~JThq-"
    "D<R<=6TIV(7z)$jAcOVO{z=W{6sc+tMN8*S$PZ9a+)zRp9RZ&RLF_Z!secMrduF5F9``QP!Ac6D2parxbMR~G8H-|G34cy4A1r3r|3d%2z*B;(_jS_{$Q-"
    "SF}b@3$4SFnVQ~A_Y4|RMxB20gpYTtH{}wn2?yG<-`#K$BC(-"
    "{`zKZTm{;cEMNM{quXqGVp5OcB)E(Cw!uQCxtM=BXzeo9kTzj#l5~EO(6T>2K2cseAr!*@k$O_MMj{xY!mbUnI-_VQFF^hc(VKc3{r5^-BKJvYdX`WtxAa#-"
    "%5MsL4-"
    "l3c)E(ZA>6+_+3q0VamJ?L@&4KB>3_=+eAl2svQGB<qz?Rh$H0CW}b9>Py3=MP&&uF$&`nL1tU9fz_n6%;6vmb%_dZAuJ2eG~41LYg<$pN>i&72F=!i_3-"
    "^vHL*yok8~rV=3cxJ4LH$p{ZA$JW@9<H7t>Lh~R!4X9Y!z)x5VQm-i@$1tG-TX~`3YNyY`tI7N|M`!}lZqg`mila(NXa^0Qnad^NVu-GYE1RTUdn;6R(_QA="
    "+TN9iLKng9omWonEEhp^3nmj546Zvb>0s>%3tVOTx~lMKEQ^PqgYMGS0Hj5FL<00a1h1s8j$npYE&7H%A8-"
    "tJKk`0K={NUWgsf(a(&^zAi?AGJ9`ey0s<>K`)omT2oF>`J&0LG;sduEWpokAp`eUciN6WN}70(V@ZSfo&E1tt4V0)WWl(^9cL_9mU^d8$?KY8~8UMo!T`g&"
    "lW%vsm%^35!Zn$5YvKp}?Q`nMBlX9MGHSEo98*4898UI%!l(J*{pI*TrWk~n%L%0L@JqSi>+$31=*FlREwj^lukw;RCbSvB^8IMZ)@fEokUo|@8UZ<>r!-"
    "Rjhj$@GDu{k-?IW{UMURA{v;BDY%B&xx{lVZ|%Z&7x}RrO4?|DXi>!v@x3?R!9~ho?D^g&KpUu=SAw`5?mq`dBXqM4!~bmTnX3"
)
STUFFIT5 = (
    "c-jjtDNRfBEK$%%)-<%VG}kpUFfdeb%t=g1$;?v-"
    "t}HG|%`MhZ@XSlr(^1GMDJihh*Do(G*Gq(`D6TBlOU}>L4~Cec&&wsnz{<eD!15YMq%bgoNrt6B0A!jlU<WKEn;96`gBTc?1VCJV2Di+zRFK{f*NBjkl8O=r"
    "oPa$Ts7nx{%jw_|FR=%*Ur#PD7k%rY6(CjV&2a7cWS_rJ*aP)+rLWFBw=Q`9b-U%K|G(^xie?D!(A}TO>G17f-"
    "iZy8uUZYZOv)|&8I`ZSIx~_j^|V9nA@7H2mTO{nx&2wh^CG%o?eZBrQ&qf6XC*hU;q;v##<%YGUF*)-&(0re3|GJQYi_i}Ne-{IFXjY%kjT0H+qC^colu;g-"
    "YY)`nSR~&^&$rkMI=><)#*)Fc)r!|4wtBtnZ?}b-"
    ">ku#4luqIZ({4c_HSBeMfjS&J`s;PSyjjX8b%ibFL~uGaqoNmC+)@Z3Z~tA4$AE84QTKAt+@DCo}AmVuuUsAtgF$k4_SV+VeJa0*FwSG>4yy)Ze^S_|IqNFF"
    "ebHNddZdAaK3*l6sJXAD4JSlW9r+#?4a0#q$^*p{BM=0^jeZ&F=zIRTkOuEW-XCI8?HT5UHhMxsbTfxn&SI8g;F`9x&7P2TMSQ4yTEHx|8mbJ6PCV7`xgJcP"
    ";ypOJ<hbyR%&_fnaQ0Q-R^Clzx<h2@h)K96=6TIHy6tMrzJe+UVdZ4j0I08<rOZBjJqi`{rgYmGmjqd*HllI`g*SFZ1KCMEp;0-T^daDCKQBxoxvCRP-mUGY"
    "m%r{-"
    "#Yc~HwyfQc0c$3=+()Lt^ITUvERFi!EC9ql|HB9Z+@vi{!s7Rilf~sA08f0w15Bp*qkL6ca}s+t+iP4W?9~p=S}CLSQ|h|0+=9<Xl9xeW}Sp4i29wO%Bw$2)"
    "LbR6V=+79O~m_e{fhpdxEdbCo>yJLwEdp-`vZXuY9_b8gqvnQ*!tJwV?ac?O8rY_s}q0K`AXY34rjmX{$H3-"
    "zh<83i@0hxYj5GVarcv#9{y#_oKqgL=C<tbm2YIyV{N8<b_(<CN-XSZSaC7nVZlDFGjHZ`duKLn@V6*4j^p@QDta(;y3bDg?a!>%7quun5C~^sI(BcX=mSwX"
    "x!sP6T!)r-e#}1GX&V=k<1TY!y?xfvWeWEMv*Z`vC@_-"
    "z(QIsSH!LCMkw9J2DGN4^&~I~7`hpLfTCr15adOL|z84R+ev;@4necbcqUp!W>e`dPTK!C}zV6?a>sK1)Y4P6vfX~5i3LE~lpH#RshcjX0^x{s5g%fM{_|1M"
    "h%kjQccU;lT>I2@%^#c2zo-LZ({zx#WsrYXC$#Bzaoj2^f<g>TSt~C&uJ&QB>w6va0nbZBxM`vkGVbeDM&3>1I=YX@C!A9>dE7?!Hv=J)au9ekfsN$J@Pn>K"
    "0%lgo1u~UDWR`k~dK3`rY|GuXE&}*m1!4FyYFRqqZzv|F>xl_+oHa}Y{TKicq?N`VTeFnDT3yi%xo8G+iDN-|jbLphzW{2iEHDL-"
    "rCkoD4a^UTfn18cV!>pSMdc-z%g%$3*x6kEL=-+JZ?{C)rwU|^OAGcwP+RGKEk9mD;m+Aqf2LSg#G@b"
)
TEXT = b"".join(b"%d bottles standing on the wall, " % n for n in range(40, 0, -1)) + bytes(300) + b"~" * 9 + bytes(range(256))
STUFFIT_FORKS = (TEXT, TEXT[::-1], TEXT[7:], b"Stored as it is", TEXT[3:], TEXT[5:])
STUFFIT5_FORKS = (TEXT[1:], TEXT[2:])


def archive(text):
    return zlib.decompress(base64.b85decode(text))


def zipped(*contents):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("Read me", b"nothing")
        for n, content in enumerate(contents):
            z.writestr(f"Folder/The disk {n}", content)
    return out.getvalue()


class Unseekable(io.RawIOBase):
    def __init__(self, out):
        self.out = out

    def writable(self):
        return True

    def write(self, data):
        return self.out.write(data)


def partitioned(volume):
    first = 3
    entry = b"PM" + struct.pack(">HIII", 0, 1, first, len(volume) // 512)
    return b"ER".ljust(512, b"\0") + entry.ljust(1024, b"\0") + volume


def raw_cd(mode, data_at):
    """A partitioned disc as a sector-by-sector copy keeps it, with an audio track behind the data."""
    def wrap(volume):
        data = partitioned(volume)
        head = (b"\0" + b"\xff" * 10 + b"\0\0\2\0" + bytes((mode,))).ljust(data_at, b"\0")
        sectors = [(head + data[at:at + 2048].ljust(2048, b"\0")).ljust(2352, b"\xaa") for at in range(0, len(data), 2048)]
        return b"".join(sectors) + b"\x12\x34" * 2352
    return wrap


def disk_copy(volume):
    return b"\x04Disk".ljust(64, b"\0") + struct.pack(">IIII", len(volume), 0, 0, 0) + b"\0\0\1\0" + volume


def mac_binary(data, resources):
    head = (b"\0\x04File".ljust(65, b"\0") + b"APPLSMPL").ljust(83, b"\0") + struct.pack(">II", len(data), len(resources))
    return head.ljust(128, b"\0") + data.ljust((len(data) + 127) // 128 * 128, b"\0") + resources


def recipe_of(forks, files):
    """A recipe that needs these forks and makes {name: (content, replace)}."""
    head = android_import.MAGIC + struct.pack(">I", len(forks)) + b"".join(struct.pack(">II", len(f), zlib.crc32(f)) for f in forks)
    index = android_import.index_pieces(forks)
    body = [android_import.packed_file(name, content, replace, android_import.steps(content, forks, index))
            for name, (content, replace) in files.items()]
    return head + struct.pack(">I", len(body)) + b"".join(body)


class StepsTest(unittest.TestCase):
    def assert_steps(self, content, pieces):
        steps = android_import.steps(content, pieces, android_import.index_pieces(pieces))
        self.assertEqual(b"".join(own + pieces[n][at:at + length] for own, n, at, length in steps), content)
        return sum(len(own) for own, *_ in steps)

    def test_changed_bytes_are_the_only_own_bytes(self):
        piece = random.Random(1).randbytes(20000)
        changed = bytearray(piece[4001:16000])
        for at in range(0, len(changed), 500):
            changed[at:at + 4] = bytes(b ^ 0xFF for b in changed[at:at + 4])
        self.assertLessEqual(self.assert_steps(bytes(changed), [piece]), 4 * 24 + 4)

    def test_unknown_and_empty_content(self):
        self.assertEqual(self.assert_steps(b"unknown content", [bytes(100)]), 15)
        self.assertEqual(self.assert_steps(b"", [bytes(100)]), 0)
        self.assertEqual(self.assert_steps(bytes(300), [bytes(100)]), 0)


@unittest.skipUnless(shutil.which("java") and shutil.which("javac"), "needs a JDK")
class ImporterTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.shared = tempfile.TemporaryDirectory(prefix="centris-importer-")
        cls.addClassCleanup(cls.shared.cleanup)
        cls.classes = os.path.join(cls.shared.name, "classes")
        os.makedirs(cls.classes)
        subprocess.run(["javac", "-d", cls.classes] + [os.path.join(JAVA, n + ".java") for n in IMPORTER_SOURCES], check=True)

    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="centris-import-")
        self.addCleanup(folder.cleanup)
        self.tmp, self.out = folder.name, os.path.join(folder.name, "out")
        os.makedirs(self.out)

    def import_copy(self, copy, recipe):
        inputs = tempfile.mkdtemp(prefix="inputs-", dir=self.tmp)
        source, recipe_path = os.path.join(inputs, "copy"), os.path.join(inputs, "recipe")
        for path, content in ((source, copy), (recipe_path, zlib.compress(recipe))):
            with open(path, "wb") as f:
                f.write(content)
        return subprocess.run(["java", "-cp", self.classes, android.IMPORTER, source, recipe_path, self.out],
                              capture_output=True, text=True, timeout=60)

    def imported(self, name):
        return android_import.read(os.path.join(self.out, name))

    def assert_finds(self, copy, forks):
        r = self.import_copy(copy, recipe_of(forks, {"all": (b"".join(forks), True)}))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.imported("all"), b"".join(forks))

    def test_stuffit_with_every_compression_it_reads(self):
        self.assert_finds(archive(STUFFIT), STUFFIT_FORKS)

    def test_stuffit5(self):
        self.assert_finds(archive(STUFFIT5), STUFFIT5_FORKS)

    def test_a_damaged_archive_is_refused(self):
        damaged = bytearray(archive(STUFFIT))
        damaged[22 + 112 + 200] ^= 0x10
        r = self.import_copy(bytes(damaged), recipe_of([TEXT], {"all": (TEXT, True)}))
        self.assertEqual(r.returncode, 1)
        self.assertIn("damaged", r.stderr)
        self.assertEqual(os.listdir(self.out), [])

    def test_disk_images_in_every_wrapping(self):
        volume = machfs.Volume()
        volume.name = "Disk"
        rng = random.Random(2)
        forks = []
        for n in range(40):
            file = machfs.File()
            file.data, file.rsrc = rng.randbytes(700 + n), rng.randbytes(1900 + n)
            forks += [file.data, file.rsrc]
            volume[f"File {n}"] = file
        image = volume.write(800 * 1024)
        for wrap in (bytes, zipped, partitioned, disk_copy, lambda v: zipped(disk_copy(v)), lambda v: mac_binary(v, b"icon"),
                     raw_cd(1, 16), raw_cd(2, 24), lambda v: zipped(raw_cd(1, 16)(v))):
            with self.subTest(wrap=wrap):
                self.assert_finds(wrap(image), forks)

    def test_a_fork_in_many_extents(self):
        block, blocks = 512, 9
        fork = random.Random(3).randbytes(block * blocks - 5)
        runs = [(20 + 2 * i, 1) for i in range(blocks)]

        def extents(some):
            return b"".join(struct.pack(">HH", *r) for r in some).ljust(12, b"\0")

        def tree(record):
            header = bytes(24) + struct.pack(">II", 1, 1) + struct.pack(">H", block)
            leaf = struct.pack(">IIBBHH", 0, 0, 0xFF, 1, len(record), 0) + b"".join(record)
            ends = [14]
            for r in record:
                ends.append(ends[-1] + len(r))
            offsets = b"".join(struct.pack(">H", e) for e in reversed(ends))
            return header.ljust(block, b"\0") + leaf.ljust(block - len(offsets), b"\0") + offsets

        overflow = tree([struct.pack(">BBIH", 7, 0, 99, start) + extents(runs[start:start + 3]) for start in (3, 6)])
        name = b"\x07" + struct.pack(">BIB", 0, 2, 1) + b"F"
        body = bytearray(102)
        body[0], body[20:24], body[26:30], body[74:86] = 2, struct.pack(">I", 99), struct.pack(">I", len(fork)), extents(runs[:3])
        catalog = tree([name + bytes(body)])
        head = bytearray(162)
        head[0:2], head[20:24], head[28:30] = b"BD", struct.pack(">I", block), struct.pack(">H", 4)
        head[130:146] = struct.pack(">I", len(overflow)) + extents([(0, 2)])
        head[146:162] = struct.pack(">I", len(catalog)) + extents([(2, 2)])
        image = bytearray(block * 60)
        image[1024:1024 + len(head)] = head
        image[4 * block:4 * block + len(overflow + catalog)] = overflow + catalog
        for i, (start, _) in enumerate(runs):
            image[(4 + start) * block:(5 + start) * block] = fork[i * block:(i + 1) * block].ljust(block, b"\0")
        self.assert_finds(bytes(image), [fork])

    def test_an_archive_in_segments_on_several_disks(self):
        whole = archive(STUFFIT)
        cuts = (0, 900, 1700, len(whole))
        for signature in (b"\x21\xcf", b"\x41\xa7"):
            headers = [(signature + struct.pack(">H", n + 1) + b"\5Setup").ljust(100, b"\0") for n in range(3)]
            segments = [headers[n] + whole[cuts[n]:cuts[n + 1]] for n in range(3)]
            for order, complete in (((2, 0, 1), True), ((2, 0), False), ((1, 2), False), ((0, 1), False)):
                with self.subTest(signature=signature, order=order):
                    disks = io.BytesIO()
                    with zipfile.ZipFile(disks, "w") as z:
                        for n in order:
                            volume = machfs.Volume()
                            file = machfs.File()
                            file.data = segments[n]
                            volume["Setup"] = file
                            z.writestr(f"disk {n}", volume.write(800 * 1024))
                    if complete:
                        self.assert_finds(disks.getvalue(), STUFFIT_FORKS)
                    else:
                        forks = [*STUFFIT_FORKS, b"on the missing disk"]
                        r = self.import_copy(disks.getvalue(), recipe_of(forks, {"all": (TEXT, True)}))
                        self.assertEqual(r.returncode, 1)
                        self.assertIn("a disk of the installer is missing", r.stderr)

    def test_an_installer_larger_than_any_original_is_refused(self):
        half = bytes(70 << 20)
        disks = zipped(*[(b"\x21\xcf" + struct.pack(">H", n) + b"\5Setup").ljust(100, b"\0") + half for n in (1, 2)])
        r = self.import_copy(disks, recipe_of([TEXT], {"all": (TEXT, True)}))
        self.assertEqual(r.returncode, 1)
        self.assertIn("the installer is too large", r.stderr)

    def test_a_zip_written_as_a_stream(self):
        fork = random.Random(7).randbytes(5000)
        out = io.BytesIO()
        with zipfile.ZipFile(Unseekable(out), "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("fork", fork)
        size_in_front_of_the_file = out.getvalue()[22:26]
        self.assertEqual(size_in_front_of_the_file, bytes(4))
        self.assert_finds(out.getvalue(), [fork])

    def test_a_zip_with_a_file_too_large_to_read_says_so(self):
        copy = bytearray(zipped(b"x" * 5000))
        entry = copy.rindex(b"PK\1\2")
        for size in (1 << 28, 0xFFFFFFFE):
            with self.subTest(size=size):
                copy[entry + 24:entry + 28] = struct.pack("<I", size)
                r = self.import_copy(bytes(copy), recipe_of([TEXT], {"all": (TEXT, True)}))
                self.assertEqual(r.returncode, 1)
                self.assertIn("too large", r.stderr)

    def test_mac_binary(self):
        forks = [random.Random(4).randbytes(500), random.Random(5).randbytes(900)]
        self.assert_finds(mac_binary(*forks), forks)

    def test_the_wrong_file_makes_nothing_and_says_so(self):
        for copy in (b"", b"PK", b"just some text", zipped(b"x" * 5000), archive(STUFFIT5)):
            with self.subTest(size=len(copy)):
                r = self.import_copy(copy, recipe_of([TEXT], {"all": (TEXT, True)}))
                self.assertEqual(r.returncode, 1)
                self.assertNotIn("Exception", r.stderr)
                self.assertEqual(os.listdir(self.out), [])

    def test_a_second_import_keeps_what_the_player_changed(self):
        recipe = recipe_of([TEXT[1:]], {"Data/Scores": (b"none", False), "original.dat": (TEXT[1:], True)})
        self.assertEqual(self.import_copy(archive(STUFFIT5), recipe).returncode, 0)
        for name in ("Data/Scores", "original.dat"):
            with open(os.path.join(self.out, name), "wb") as f:
                f.write(b"changed")
        self.assertEqual(self.import_copy(archive(STUFFIT5), recipe).returncode, 0)
        self.assertEqual((self.imported("Data/Scores"), self.imported("original.dat")), (b"changed", TEXT[1:]))

    def test_no_file_leaves_the_folder(self):
        r = self.import_copy(archive(STUFFIT5), recipe_of([TEXT[1:]], {"../outside": (b"x", True)}))
        self.assertEqual(r.returncode, 1)
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "outside")))

    def test_sample_programs_are_imported_as_an_ordinary_build_extracts_them(self):
        for program in (sample_programs.m68k_program, sample_programs.ppc_program):
            with self.subTest(program=program.__name__):
                folder = tempfile.mkdtemp(dir=self.tmp)
                source = os.path.join(folder, "sample.dsk")
                with open(source, "wb") as f:
                    f.write(program())
                with open(os.path.join(folder, "game.toml"), "w", encoding="utf-8") as f:
                    f.write('[game]\nname = "Sample"\n')
                game = dataclasses.replace(config.load(folder), embed_original=False)
                with contextlib.redirect_stdout(io.StringIO()):
                    build.generate(game, source)
                recipe = os.path.join(folder, "recipe")
                android.write_recipe(game, source, recipe)
                android.assert_imports(self.kit(), game, source, self.classes, recipe)

    def kit(self):
        return dataclasses.replace(android.Toolkit(*[""] * len(dataclasses.fields(android.Toolkit))), java="java")


class LeakTest(unittest.TestCase):
    def test_a_recipe_with_a_block_of_the_original_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            original, recipe = os.path.join(folder, "original"), os.path.join(folder, "recipe")
            content = random.Random(6).randbytes(4096)
            for path, data in ((original, content), (recipe, recipe_of([bytes(100)], {"all": (content, True)}))):
                with open(path, "wb") as f:
                    f.write(data)
            with self.assertRaises(PackageError):
                assert_without_original(recipe, [original])

    def test_a_table_that_only_counts_is_no_leak(self):
        table = b"".join(struct.pack(">H", n) for n in range(0x48, 0x48 + 128))
        self.assertEqual(list(telling_blocks(table)), [])
        self.assertEqual(len(list(telling_blocks(table[:-2] + b"\0\0"))), 1)


if __name__ == "__main__":
    unittest.main()
