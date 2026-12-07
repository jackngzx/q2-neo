#!/usr/bin/env python3
"""Generate and inspect assets/lang/kanji.bin — compact Japanese Kanji -> romaji reading table.

Binary format (little-endian, read by patch/romanize.c):
  Header (8 bytes): b'Q2KJ' + u16 count + u16 reserved(0)
  Index  (count * 4 bytes, sorted ascending by cp): u16 cp + u16 pool_offset
  Pool   (<= 65535 bytes): NUL-terminated '/' separated folded ASCII readings per kanji

Folded form matches patch/romanize.c romaji_fold():
  - lowercase ASCII a-z only (non-letters stripped)
  - Hepburn / Kunrei equivalence: shi->si, chi->ti, tsu->tu, fu->hu, ji/di->zi, du->zu,
    sha/shu/sho->sya/syu/syo, cha/chu/cho->tya/tyu/tyo, ja/ju/jo->zya/zyu/zyo, tch->tt
  - long-vowel collapse: ou/oo/oh->o, uu->u, aa->a, ii->i, ee->e

Usage:
  python3 tools/kanji_table.py generate assets/lang/kanji.bin   # macOS (uses CoreFoundation ja_JP)
  python3 tools/kanji_table.py verify assets/lang/kanji.bin     # validate format on any platform
"""
import ctypes
import pathlib
import struct
import sys

MAGIC = b'Q2KJ'
MAX_READINGS = 4

# Curated primary + rendaku/name readings for high-frequency Japanese music/artist/album kanji
# (supplementing CoreFoundation solo + compound extraction).
EXTRA_READINGS: dict[str, tuple[str, ...]] = {
    '音': ('oto', 'on'), '楽': ('gaku', 'raku', 'tano'), '夜': ('yoru', 'ya', 'yo'),
    '星': ('hoshi', 'sei'), '花': ('hana', 'ka'), '空': ('sora', 'kuu', 'kara'),
    '海': ('umi', 'kai'), '愛': ('ai',), '恋': ('koi', 'ren'), '夢': ('yume', 'mu'),
    '光': ('hikari', 'kou', 'hika'), '風': ('kaze', 'fuu'), '雪': ('yuki', 'setsu'),
    '春': ('haru', 'shun'), '夏': ('natsu', 'ka'), '秋': ('aki', 'shuu'), '冬': ('fuyu', 'tou'),
    '心': ('kokoro', 'shin'), '君': ('kimi', 'kun'), '名': ('na', 'mei'), '時': ('toki', 'ji'),
    '世': ('se', 'yo'), '界': ('kai',), '月': ('tsuki', 'getsu', 'gatsu'),
    '日': ('hi', 'bi', 'nichi', 'ka'), '天': ('ten', 'ama'), '雨': ('ame', 'u'),
    '声': ('koe', 'sei'), '歌': ('uta', 'ka'), '曲': ('kyoku', 'maga'), '神': ('kami', 'shin', 'jin'),
    '桜': ('sakura', 'ou'), '東': ('tou', 'higashi'), '京': ('kyou', 'kei'),
    '青': ('ao', 'sei'), '白': ('shiro', 'haku', 'shira'), '黒': ('kuro', 'koku'),
    '赤': ('aka', 'seki'), '金': ('kin', 'kane'), '銀': ('gin',), '水': ('mizu', 'sui'),
    '火': ('hi', 'bi', 'ka'), '木': ('ki', 'gi', 'moku'), '森': ('mori', 'shin'),
    '林': ('hayashi', 'rin'), '山': ('yama', 'san', 'zan'), '川': ('kawa', 'gawa', 'sen'),
    '道': ('michi', 'dou'), '街': ('machi', 'gai'), '町': ('machi', 'chou'),
    '人': ('hito', 'jin', 'nin', 'bito'), '生': ('sei', 'i', 'u', 'nama'),
    '米': ('yone', 'kome', 'bei'), '津': ('tsu', 'zu', 'shin'), '玄': ('gen', 'ken'),
    '師': ('shi',), '宇': ('u',), '多': ('ta', 'da', 'oo'), '田': ('ta', 'da'),
    '島': ('shima', 'jima', 'tou'), '橋': ('hashi', 'bashi', 'kyou'),
    '本': ('moto', 'hon', 'bon'), '中': ('naka', 'chuu'), '大': ('oo', 'dai', 'tai'),
    '小': ('ko', 'shou', 'o'), '新': ('shin', 'ara'), '高': ('taka', 'kou'),
    '野': ('no', 'ya'), '村': ('mura', 'son'), '井': ('i',), '藤': ('fuji', 'tou'),
    '佐': ('sa',), '鈴': ('suzu', 'rei'), '渡': ('wata', 'to'), '辺': ('be', 'hen', 'nabe'),
    '松': ('matsu', 'shou'), '吉': ('yoshi', 'kichi'), '石': ('ishi', 'seki'),
    '僕': ('boku',), '私': ('watashi', 'shi'), '俺': ('ore',), '彼': ('kare', 'kano'),
    '涙': ('namida', 'rui'), '瞳': ('hitomi', 'dou'), '笑': ('wara', 'emi', 'shou'),
    '泣': ('na',), '走': ('hashi', 'sou'), '駆': ('ka', 'ku'), '飛': ('to', 'hi'),
    '舞': ('mai', 'bu'), '咲': ('sa',), '散': ('chi', 'san'), '消': ('ki', 'shou'),
    '届': ('todo',), '想': ('omo', 'sou'), '思': ('omo', 'shi'), '願': ('nega', 'gan'),
    '祈': ('ino', 'ki'), '誓': ('chika',), '約': ('yaku',), '束': ('soku', 'taba'),
    '永': ('ei', 'naga'), '遠': ('too', 'en'), '未': ('mi',), '来': ('rai', 'ku', 'ki'),
    '過': ('su', 'ka'), '去': ('sa', 'kyo'), '今': ('ima', 'kon'),
    '明': ('a', 'aka', 'mei', 'asu'), '昨': ('saku',), '朝': ('asa', 'chou'),
    '昼': ('hiru', 'chuu'), '夕': ('yuu', 'seki'), '晩': ('ban',), '真': ('ma', 'shin'),
    '路': ('michi', 'ji', 'ro'), '駅': ('eki',), '虹': ('niji',), '雷': ('kaminari', 'rai'),
    '炎': ('honoo', 'en'), '氷': ('koori', 'hyou'), '鏡': ('kagami', 'kyou'),
    '影': ('kage', 'ei'), '闇': ('yami',), '姫': ('hime',), '王': ('ou',),
    '少': ('shou', 'suko'), '年': ('nen', 'toshi'), '女': ('onna', 'jo'),
    '男': ('otoko', 'dan'), '子': ('ko', 'shi'), '美': ('mi', 'bi', 'utsuku'),
    '優': ('yasa', 'yuu'), '強': ('tsuyo', 'kyou'), '弱': ('yowa', 'jaku'),
    '悲': ('kana', 'hi'), '寂': ('sabi', 'jaku'), '切': ('setsu', 'ki'),
    '痛': ('ita', 'tsuu'), '温': ('atata', 'on'), '冷': ('tsume', 'rei'),
    '甘': ('ama', 'kan'), '苦': ('kuru', 'niga', 'ku'), '静': ('shizu', 'sei'),
    '響': ('hibi', 'kyou'), '奏': ('kana', 'sou'), '踊': ('odo',), '眠': ('nemu', 'min'),
    '目': ('me', 'moku'), '覚': ('sa', 'obo', 'kaku'), '忘': ('wasu',),
    '待': ('ma', 'tai'), '会': ('a', 'kai'), '逢': ('a',), '別': ('waka', 'betsu'),
    '帰': ('kae', 'ki'), '戻': ('modo',), '始': ('haji', 'shi'), '終': ('owa', 'shuu'),
    '続': ('tsuzu', 'zoku'), '変': ('ka', 'hen'), '守': ('mamo', 'shu'),
    '信': ('shin',), '死': ('shi',), '命': ('inochi', 'mei'), '魂': ('tamashii', 'kon'),
    '絆': ('kizuna',), '奇': ('ki',), '跡': ('seki', 'ato'), '秘': ('hi',),
    '密': ('mitsu',), '幻': ('maboroshi', 'gen'), '紅': ('kurenai', 'beni', 'kou'),
    '蓮': ('ren', 'hasu'), '華': ('hana', 'ka'), '蝶': ('chou',), '鳥': ('tori', 'chou'),
    '翼': ('tsubasa', 'yoku'), '羽': ('hane', 'ha', 'u'), '猫': ('neko',), '犬': ('inu',),
    '狼': ('ookami',), '龍': ('ryuu', 'tatsu'), '竜': ('ryuu', 'tatsu'), '鬼': ('oni', 'ki'),
    '魔': ('ma',), '法': ('hou',), '使': ('shi', 'tsuka'), '悪': ('aku', 'waru'),
    '罪': ('tsumi', 'zai'), '罰': ('batsu',), '希': ('ki',), '望': ('bou', 'nozo'),
    '絶': ('zetsu', 'ta'), '孤': ('ko',), '独': ('doku', 'hito'), '自': ('ji',),
    '由': ('yuu', 'yoshi'), '平': ('hei', 'taira'), '和': ('wa', 'kazu'),
    '幸': ('shiawa', 'sachi', 'kou'), '福': ('fuku',), '運': ('un',), '縁': ('en', 'fuchi'),
    '百': ('hyaku', 'momo'), '千': ('sen', 'chi'), '万': ('man', 'ban'), '億': ('oku',),
    '一': ('ichi', 'hito', 'i'), '二': ('ni', 'futa'), '三': ('san', 'mi'),
    '四': ('shi', 'yon', 'yo'), '五': ('go', 'itsu'), '六': ('roku', 'mu'),
    '七': ('nana', 'shichi'), '八': ('hachi', 'ya'), '九': ('kyuu', 'ku', 'kokono'),
    '十': ('juu', 'too'), '零': ('rei', 'zero'), '零': ('rei', 'zero'),
    '坂': ('saka', 'zaka'), '乃': ('no',), '欅': ('keyaki',), '櫻': ('sakura',),
    '嵐': ('arashi',), '椎': ('shii',), '林': ('hayashi', 'rin', 'ringo'),
    '檎': ('go', 'ringo'), '久': ('hisa', 'ku'), '譲': ('jou', 'yuzu'),
    '澤': ('sawa', 'zawa'), '弘': ('hiro',), '之': ('yuki', 'no'),
    '梶': ('kaji',), '浦': ('ura',), '由': ('yu', 'yoshi'), '紀': ('ki',),
    '菅': ('kan', 'suga'), '洋': ('you',), '平': ('hei', 'taira'),
    '坂': ('saka', 'zaka'), '龍': ('ryuu',), '一': ('ichi', 'hito'),
    '竹': ('take', 'chiku'), '内': ('uchi', 'nai'),
    '山': ('yama', 'san', 'zan'), '下': ('shita', 'ka', 'ge'), '達': ('tatsu', 'datsu'),
    '郎': ('rou',), '松': ('matsu', 'shou'), '任': ('tou', 'nin'), '谷': ('tani', 'ya'),
    '桑': ('kuwa',), '佳': ('kei', 'ka'), '祐': ('suke', 'yuu'),
    '福': ('fuku',), '雅': ('masa', 'ga'), '治': ('haru', 'ji', 'chi'),
    '星': ('hoshi', 'sei'), '源': ('gen', 'minamoto'),
    '藤': ('fuji', 'tou'), '風': ('kaze', 'fuu'), '井': ('i',),
    '髭': ('hige',), '男': ('otoko', 'dan'), '主': ('shu', 'nushi'), '義': ('gi',),
    '緑': ('midori', 'ryoku'), '黄': ('ki', 'kou'), '社': ('sha',),
    '紫': ('murasaki', 'shi'), '陽': ('you', 'hi'), '向': ('muka', 'kou', 'hinata'),
    '日': ('hi', 'bi', 'nichi', 'ka'), '倉': ('kura', 'sou'), '麻': ('asa', 'ma'),
    '衣': ('i', 'koromo'), '浜': ('hama',), '崎': ('saki', 'zaki'), '歩': ('ayu', 'ho'),
    '安': ('a', 'an', 'yasu'), '室': ('muro', 'shitsu'), '奈': ('na',), '恵': ('e', 'megu', 'kei'),
    '倖': ('kou',), '來': ('ku', 'rai'), '中': ('naka', 'chuu'), '島': ('shima', 'jima', 'tou'),
    '嘉': ('ka', 'yoshi'), '絢': ('aya',), '香': ('ka', 'kou', 'kao'),
    '西': ('nishi', 'sai', 'sei'), '北': ('kita', 'hoku'), '南': ('minami', 'nan'),
    '電': ('den',), '話': ('wa', 'hana'), '車': ('kuruma', 'sha'), '気': ('ki', 'ke'),
    '持': ('mo', 'ji'), '手': ('te', 'shu'), '足': ('ashi', 'soku'), '口': ('kuchi', 'kou'),
    '耳': ('mimi', 'ji'), '頭': ('atama', 'tou', 'zu'), '顔': ('kao', 'gan'),
    '体': ('karada', 'tai'), '血': ('chi', 'ketsu'), '骨': ('hone', 'kotsu'),
    '言': ('koto', 'i', 'gen'), '葉': ('ha', 'ba', 'you'), '語': ('go', 'kata'),
    '物': ('mono', 'butsu', 'motsu'), '事': ('koto', 'ji'), '場': ('ba', 'jou'),
    '所': ('tokoro', 'sho'), '間': ('aida', 'ma', 'kan'), '中': ('naka', 'chuu'),
    '外': ('soto', 'gai'), '上': ('ue', 'a', 'jou'), '前': ('mae', 'zen'),
    '後': ('ato', 'ushi', 'go'), '右': ('migi', 'u'), '左': ('hidari', 'sa'),
    '内': ('uchi', 'nai'), '国': ('kuni', 'koku'), '家': ('ie', 'ka', 'ya'),
    '部': ('bu',), '屋': ('ya', 'oku'), '窓': ('mado',), '扉': ('tobira',),
    '鍵': ('kagi',), '計': ('kei', 'haka'), '色': ('iro', 'shoku'),
    '絵': ('e', 'kai'), '画': ('ga', 'kaku'), '映': ('ei', 'utsu'), '写': ('sha', 'utsu'),
    '紙': ('kami', 'shi'), '手': ('te', 'shu'), '書': ('sho', 'ka'), '読': ('yo', 'doku'),
    '見': ('mi', 'ken'), '聞': ('ki', 'bun'), '知': ('shi', 'chi'), '分': ('wa', 'bun', 'fun'),
    '行': ('i', 'yu', 'kou'), '出': ('de', 'da', 'shutsu'), '入': ('i', 'hai', 'nyuu'),
    '立': ('ta', 'ritsu'), '座': ('suwa', 'za'), '歩': ('aru', 'ayu', 'ho'),
    '止': ('to', 'ya', 'shi'), '動': ('ugo', 'dou'), '働': ('hatara',),
    '休': ('yasu', 'kyuu'), '遊': ('aso', 'yuu'), '食': ('ta', 'shoku'),
    '飲': ('no', 'in'), '買': ('ka', 'bai'), '売': ('u', 'bai'), '作': ('tsuku', 'saku'),
    '使': ('tsuka', 'shi'), '送': ('oku', 'sou'), '受': ('u', 'ju'), '渡': ('wata', 'to'),
    '開': ('hira', 'a', 'kai'), '閉': ('to', 'shi', 'hei'), '押': ('o',), '引': ('hi', 'in'),
    '抱': ('da', 'ida', 'hou'), '触': ('fu', 'sawa', 'shoku'), '呼': ('yo', 'ko'),
    '答': ('kota', 'tou'), '問': ('to', 'mon'), '探': ('saga', 'tan'),
    '見': ('mi', 'ken'), '付': ('tsu', 'fu'), '残': ('noko', 'zan'), '落': ('o', 'raku'),
    '流': ('naga', 'ryuu'), '燃': ('mo', 'nen'), '溶': ('to', 'you'), '凍': ('koo', 'tou'),
    '揺': ('yu', 'you'), '輝': ('kagaya', 'ki'), '照': ('te', 'shou'), '隠': ('kaku', 'in'),
    '迷': ('mayo', 'mei'), '信': ('shin',), '疑': ('utaga', 'gi'), '許': ('yuru', 'kyo'),
    '怒': ('oko', 'ika', 'do'), '喜': ('yoroko', 'ki'), '驚': ('odoro', 'kyou'),
    '怖': ('kowa',), '恐': ('oso', 'kyou'), '危': ('abu', 'ki'), '暗': ('kura', 'an'),
    '深': ('fuka', 'shin'), '広': ('hiro', 'kou'), '長': ('naga', 'chou'),
    '短': ('mijika', 'tan'), '速': ('haya', 'soku'), '早': ('haya', 'sou'),
    '遅': ('oso', 'chi'), '近': ('chika', 'kin'), '重': ('omo', 'juu'), '軽': ('karu', 'kei'),
    '熱': ('atsu', 'netsu'), '寒': ('samu', 'kan'), '暑': ('atsu', 'sho'),
    '古': ('furu', 'ko'), '若': ('waka', 'jaku'), '良': ('yo', 'ryou'), '好': ('su', 'kou'),
    '嫌': ('kira', 'iya'), '正': ('tada', 'sei', 'shou'), '違': ('chiga', 'i'),
    '同': ('ona', 'dou'), '全': ('zen', 'sube'), '半': ('han', 'naka'), '無': ('mu', 'na', 'bu'),
    '有': ('a', 'yuu'), '非': ('hi',), '不': ('fu', 'bu'), '反': ('han',), '再': ('sai', 'futa'),
    '初': ('hatsu', 'haji', 'sho'), '最': ('sai', 'motto'), '超': ('chou', 'ko'),
    '極': ('kyoku', 'kiwa'), '完': ('kan',), '純': ('jun',), '聖': ('sei', 'hijiri'),
    '銀': ('gin',), '河': ('kawa', 'ka', 'ga'), '鉄': ('tetsu',), '鋼': ('hagane', 'kou'),
    '剣': ('ken', 'tsurugi'), '刀': ('katana', 'tou'), '槍': ('yari',), '盾': ('tate',),
    '城': ('shiro', 'jou'), '戦': ('tataka', 'sen'), '勝': ('ka', 'shou'), '負': ('ma', 'fu'),
    '勇': ('yuu', 'isa'), '英': ('ei',), '雄': ('yuu', 'o'), '伝': ('den', 'tsuta'),
    '説': ('setsu', 'to'), '記': ('ki',), '憶': ('oku',), '録': ('roku',),
    '詩': ('shi', 'uta'), '詞': ('shi', 'kotoba'), '韻': ('in',), '律': ('ritsu',),
    '節': ('setsu', 'fushi'), '調': ('chou', 'shira'), '和': ('wa', 'kazu'),
    '弦': ('gen', 'tsuru'), '笛': ('fue',), '鐘': ('kane', 'shou'), '鼓': ('ko', 'tsuzumi'),
    '声': ('koe', 'sei'), '叫': ('sake',), '囁': ('sasaya',), '呟': ('tsubuya',),
    '唇': ('kuchibiru',), '指': ('yubi', 'shi'), '肩': ('kata',), '背': ('se', 'hai'),
    '胸': ('mune', 'kyou'), '鼓': ('ko',), '動': ('ugo', 'dou'), '息': ('iki', 'soku'),
    '吐': ('ha', 'to'), '吸': ('su', 'kyuu'), '脈': ('myaku',), '熱': ('netsu', 'atsu'),
    '街': ('machi', 'gai'), '灯': ('akari', 'hi', 'tou'), '光': ('hikari', 'kou'),
    '星': ('hoshi', 'sei'), '座': ('za',), '宙': ('chuu', 'sora'), '宇': ('u',),
    '球': ('kyuu', 'tama'), '地': ('chi', 'ji'), '陸': ('riku',), '波': ('nami', 'ha'),
    '潮': ('shio', 'chou'), '砂': ('suna', 'sa'), '浜': ('hama',), '岸': ('kishi', 'gan'),
    '霧': ('kiri', 'mu'), '霞': ('kasumi',), '露': ('tsuyu', 'ro'), '霜': ('shimo',),
    '嵐': ('arashi',), '雷': ('kaminari', 'rai'), '稲': ('ina', 'ine'), '妻': ('tsuma', 'sai'),
    '陽': ('you', 'hi'), '射': ('sa', 'sha'), '夕': ('yuu',), '焼': ('ya', 'shou'),
    '暮': ('ku', 'bo'), '暁': ('akatsuki',), '黎': ('rei',), '宵': ('yoi',),
    '咲': ('sa',), '蕾': ('tsubomi',), '枯': ('ka',),
    '葉': ('ha', 'ba', 'you'), '枝': ('eda',), '根': ('ne', 'kon'), '種': ('tane', 'shu'),
    '実': ('mi', 'jitsu'), '果': ('ha', 'ka'), '草': ('kusa', 'sou'), '芝': ('shiba',),
    '竹': ('take', 'chiku'), '梅': ('ume', 'bai'), '桃': ('momo', 'tou'), '椿': ('tsubaki',),
    '菊': ('kiku',), '薔': ('ba',), '薇': ('ra',), '百': ('hyaku', 'momo'), '合': ('a', 'gou', 'yuri'),
    '葵': ('aoi',), '楓': ('kaede',), '柳': ('yanagi',), '桂': ('katsura',),
}


def romaji_fold(s: str) -> str:
    """Canonical folded romaji matching patch/romanize.c romaji_fold()."""
    # Keep ASCII letters only, lowercased
    a = ''.join(c for c in s.lower() if 'a' <= c <= 'z')
    # Digraph / Kunrei-Hepburn normalization
    for old, new in (
        ('tch', 'tt'),
        ('sha', 'sya'), ('shu', 'syu'), ('sho', 'syo'),
        ('cha', 'tya'), ('chu', 'tyu'), ('cho', 'tyo'),
        ('ja', 'zya'), ('ju', 'zyu'), ('jo', 'zyo'),
        ('shi', 'si'), ('chi', 'ti'), ('tsu', 'tu'),
        ('fu', 'hu'), ('ji', 'zi'), ('di', 'zi'), ('du', 'zu'),
    ):
        a = a.replace(old, new)
    # Long vowel collapse
    for old, new in (('ou', 'o'), ('oo', 'o'), ('oh', 'o'), ('uu', 'u'), ('aa', 'a'), ('ii', 'i'), ('ee', 'e')):
        while old in a:
            a = a.replace(old, new)
    return a


def _cf_extract() -> dict[int, list[str]]:  # pragma: no cover
    """Extract Japanese kanji readings via macOS CoreFoundation ja_JP tokenizer."""
    cf = ctypes.CDLL('/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation')
    cf.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
    cf.CFStringCreateWithCString.restype = ctypes.c_void_p
    cf.CFLocaleCreate.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    cf.CFLocaleCreate.restype = ctypes.c_void_p
    cf.CFStringGetLength.argtypes = [ctypes.c_void_p]
    cf.CFStringGetLength.restype = ctypes.c_long
    cf.CFStringGetCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]
    cf.CFStringGetCString.restype = ctypes.c_bool
    cf.CFRelease.argtypes = [ctypes.c_void_p]

    class CFRange(ctypes.Structure):
        _fields_ = [('location', ctypes.c_long), ('length', ctypes.c_long)]

    cf.CFStringTokenizerCreate.argtypes = [ctypes.c_void_p, ctypes.c_void_p, CFRange, ctypes.c_ulong, ctypes.c_void_p]
    cf.CFStringTokenizerCreate.restype = ctypes.c_void_p
    cf.CFStringTokenizerAdvanceToNextToken.argtypes = [ctypes.c_void_p]
    cf.CFStringTokenizerAdvanceToNextToken.restype = ctypes.c_ulong
    cf.CFStringTokenizerCopyCurrentTokenAttribute.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
    cf.CFStringTokenizerCopyCurrentTokenAttribute.restype = ctypes.c_void_p

    utf8 = 0x08000100
    ja_id = cf.CFStringCreateWithCString(None, b'ja_JP', utf8)
    ja_loc = cf.CFLocaleCreate(None, ja_id)
    buf = ctypes.create_string_buffer(256)

    def read_ja(text: str) -> str:
        s = cf.CFStringCreateWithCString(None, text.encode('utf-8'), utf8)
        tok = cf.CFStringTokenizerCreate(None, s, CFRange(0, cf.CFStringGetLength(s)), 0, ja_loc)
        out = []
        while cf.CFStringTokenizerAdvanceToNextToken(tok):
            lat = cf.CFStringTokenizerCopyCurrentTokenAttribute(tok, 1 << 16)
            if lat:
                cf.CFStringGetCString(lat, buf, 256, utf8)
                out.append(buf.value.decode('utf-8'))
                cf.CFRelease(lat)
        cf.CFRelease(tok)
        cf.CFRelease(s)
        return ''.join(out)

    # Probe suffixes to pull on'yomi and kun'yomi where CoreFoundation splits them cleanly
    probes = (('的', 'teki'), ('化', 'ka'), ('性', 'sei'), ('の', 'no'), ('が', 'ga'))
    table: dict[int, list[str]] = {}
    for cp in range(0x4e00, 0x9fa6):
        ch = chr(cp)
        cands: list[str] = []
        if ch in EXTRA_READINGS:
            for r in EXTRA_READINGS[ch]:
                f = romaji_fold(r)
                if f and f not in cands:
                    cands.append(f)
        solo = read_ja(ch)
        if solo and solo.isascii():
            f = romaji_fold(solo)
            if f and f not in cands:
                cands.append(f)
        if cands:
            for suf, strip in probes:
                if len(cands) >= MAX_READINGS:
                    break
                pr = read_ja(ch + suf)
                if pr.isascii() and pr.endswith(strip) and len(pr) > len(strip):
                    raw = pr[:-len(strip)]
                    # Skip truncated sokuon stems (ending in consonant other than 'n')
                    if raw and (raw[-1] in 'aeioun'):
                        f = romaji_fold(raw)
                        if f and f not in cands:
                            cands.append(f)
            table[cp] = cands[:MAX_READINGS]
    return table


def pack(table: dict[int, list[str]]) -> bytes:
    """Pack sorted cp -> readings dict into Q2KJ binary format."""
    items = sorted(table.items())
    pool = bytearray()
    index = bytearray()
    for cp, readings in items:
        assert 0x4e00 <= cp <= 0x9fff, f'out of range cp 0x{cp:x}'
        clean = [r for r in readings if r and r.isascii() and r.isalpha()]
        assert clean, f'empty readings for 0x{cp:x}'
        off = len(pool)
        assert off <= 0xffff, f'pool overflow at {off}'
        index += struct.pack('<HH', cp, off)
        pool += ('/'.join(clean)).encode('ascii') + b'\0'
    assert len(pool) <= 0xffff, f'pool too large: {len(pool)}'
    header = MAGIC + struct.pack('<HH', len(items), 0)
    return bytes(header + index + pool)


def unpack(data: bytes) -> dict[int, list[str]]:
    """Unpack and validate Q2KJ binary table."""
    if len(data) < 8 or data[:4] != MAGIC:
        raise ValueError('bad kanji table magic')
    count, reserved = struct.unpack_from('<HH', data, 4)
    if reserved != 0 or len(data) < 8 + 4 * count:
        raise ValueError('bad kanji table header')
    pool_base = 8 + 4 * count
    pool = data[pool_base:]
    out: dict[int, list[str]] = {}
    prev_cp = -1
    for i in range(count):
        cp, off = struct.unpack_from('<HH', data, 8 + 4 * i)
        if cp <= prev_cp or off >= len(pool):
            raise ValueError(f'corrupt entry {i}')
        prev_cp = cp
        end = pool.index(0, off)
        val = pool[off:end].decode('ascii')
        parts = val.split('/')
        if not parts or any(not p or not p.isalpha() or not p.islower() for p in parts):
            raise ValueError(f'bad readings at 0x{cp:x}: {val!r}')
        out[cp] = parts
    return out


def main(argv: list[str]) -> int:
    if len(argv) == 2 and argv[0] == 'generate':  # pragma: no cover
        table = _cf_extract()
        blob = pack(table)
        out = pathlib.Path(argv[1])
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(blob)
        parsed = unpack(blob)
        print(f'Generated {out}: {len(parsed)} kanji, {len(blob):,} bytes (pool {len(blob) - 8 - 4 * len(parsed):,} bytes)')
        return 0
    if len(argv) == 2 and argv[0] == 'verify':
        blob = pathlib.Path(argv[1]).read_bytes()
        parsed = unpack(blob)
        print(f'Verified {argv[1]}: {len(parsed)} kanji, {len(blob):,} bytes')
        return 0
    print('usage: kanji_table.py generate|verify PATH', file=sys.stderr)
    return 2


if __name__ == '__main__':  # pragma: no cover
    sys.exit(main(sys.argv[1:]))
