// The names: songs by their titles in the game's English texts (MusicName), then the longest known beginning ("BakeryKing_": Octo Oven),
// then the rest word by word. A word nobody is sure of stays as the game has it: the launcher always shows the game's name beneath.
#include "sound_names.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

namespace {
using std::string;

// after STRM_; "_Minigame" alone at the end: the same song in Squid Beatz
const char* const kSongs = R"(
3GoBattle_Octa=Splattack! (Octo) - Dedf1sh
AfterLastBoss01_Demo_Octa=After the final battle 1 (Octo Expansion cutscene)
AfterLastBoss02_Demo_Octa=After the final battle 2 (Octo Expansion cutscene)
AfterMixerDestruction_Demo_Octa=After the blender breaks (Octo Expansion cutscene)
Agent3Appear_Demo_Octa=Agent 3 appears (Octo Expansion cutscene)
BaseCamp2nd_Octa=Central Station music 2 (Octo Expansion)
BaseCamp3rd_Octa=Central Station music 3 (Octo Expansion)
BaseCamp4th_Octa=Central Station music 4 (Octo Expansion)
BaseCamp5th_Octa=Central Station music 5 (Octo Expansion)
BaseCampBasic_Octa=Central Station music (Octo Expansion)
BaseCamp_Idol_Appear01_Octa=Pearl and Marina appear 1 (Octo Expansion)
BaseCamp_Idol_Appear02_Octa=Pearl and Marina appear 2 (Octo Expansion)
BeforeLastBoss2_Demo_Octa=Before the final battle 2 (Octo Expansion cutscene)
BeforeLastBoss_Demo_Octa=Before the final battle (Octo Expansion cutscene)
BootScene=Title screen music
Chat_Hime01_Octa=Pearl's chat music (Octo Expansion)
Chat_Iida01_Octa=Marina's chat music (Octo Expansion)
CoopEvent=Fishing Frenzy - ω-3 (Salmon Run, special wave)
CoopHeavy=Frantic Aspic - ω-3 (Salmon Run)
CoopMain=Deluge Dirge - ω-3 (Salmon Run)
CoopResult=Ever Further - Grizzco Industries (Salmon Run results)
CoopTutorial=Salmon Run training music
Daibutsu00_Octa=Giant statue music (Octo Expansion)
Daibutsu0_searched_Octa=Giant statue music, spotted (Octo Expansion)
Daibutsu1_Octa=Nasty Majesty - Off the Hook (Octo Expansion)
Daibutsu2_Octa=Shark Bytes - Off the Hook (Octo Expansion)
DenwaThemeShort_Octa=Telephone theme, short (Octo Expansion)
DenwaTheme_Octa=Telephone theme (Octo Expansion)
Departure01_Octa=Escape music 1 (Octo Expansion)
Departure02_Octa=Escape music 2 (Octo Expansion)
Departure03_1=#5 thirsty - Dedf1sh
Departure03_1_Octa=#5 thirsty - Dedf1sh (Octo Expansion)
Departure03_Octa=Escape music 3 (Octo Expansion)
Fes_Plaza_Title=Title screen music, Splatfest
LastBoss01_Minigame_Octa=Fly Octo Fly ~ Ebb & Flow (Octo) - Off the Hook (Squid Beatz)
LastBoss01_Octa=Fly Octo Fly ~ Ebb & Flow (Octo) - Off the Hook (final battle)
LastBoss1=Bomb Rush Blush - DJ Octavio feat. Callie (final boss)
LastBoss2=Tidal Rush - DJ Octavio feat. Callie vs. Marie (final boss)
LastBossStartDemo_Octa=Final battle begins (Octo Expansion cutscene)
Lobby=Without a Dop Doubt (lobby)
LobbyCoop=Happy Little Workers - Grizzco Industries (Salmon Run lobby)
Lobby_Ikatcha=Squid Beatz menu music
Matching_Versus=Dubble Bath (DIY Remix) - Bob Dub (waiting for players)
Matching_Versus_Others=Waiting for players, other modes
Mission01_Blitz_Bossa=The Girl from Inkopolis - Turquoise October (Hero Mode)
Mission02_Blitz_Maji=Buoyant Boogie - Turquoise October (Hero Mode)
Mission03_Blitz_Joban=Octo Eight-Step - Turquoise October (Hero Mode)
Mission04_Blitz_Spacy=Shooting Starfish - Turquoise October (Hero Mode)
Mission01_Gambit=Hero Mode music 1 from Splatoon 1
Mission01_Gambit_Last=Hero Mode music 1 from Splatoon 1, end of the level
Mission02_Gambit=Hero Mode music 2 from Splatoon 1
Mission02_Gambit_Last=Hero Mode music 2 from Splatoon 1, end of the level
Mission05_Gambit_Rival=Octoling music from Splatoon 1
Mission05_Gambit_Rival_Last=Octoling music from Splatoon 1, end of the level
Mission_BossCamera=Boss appears (Hero Mode)
Mission_Boss_Blitz=Octarmaments - Turquoise October (Hero Mode boss)
Mission_LastBossCamera1=Final boss appears 1 (Hero Mode)
Mission_LastBossCamera2=Final boss appears 2 (Hero Mode)
MixerComplete_Demo_Octa=The blender is complete (Octo Expansion cutscene)
News=Inkopolis News - Off the Hook
News02=Inkopolis News 2 - Off the Hook
News_Ending=Inkopolis News, end
PlayerMake=Fest Zest - Off the Hook (creating your character)
PlayerMake_Octa=Creating your Octoling (Octo Expansion)
Plaza_1stTime_Demo_Day=Inkopolis Square, first visit
Plaza_Fes=Color Pulse - Off the Hook (Inkopolis Square, Splatfest)
Plaza_Fes_Combined=Inkopolis Square, Splatfest, combined
Poem_Octa=Poem music (Octo Expansion)
Shiokara2017=Spicy Calamari Inkantation - Squid Sisters
ShootingRange=Shooting range music
Shop=New You - DJ Real Sole (shops)
Showdown_Octa=Showdown music (Octo Expansion)
StaffRoll=Fresh Start - Squid Sisters (credits)
StaffRoll_Octa=Into the Light - Off the Hook (Octo Expansion credits)
Stage_8ball_Octa=8-ball level music (Octo Expansion)
Stage_Aim_Octa=Aiming level music (Octo Expansion)
Stage_Jingi_Octa=Thang found, level music (Octo Expansion)
Stage_March=#14 crush - Dedf1sh
Stage_March_Octa=#14 crush - Dedf1sh (Octo Expansion)
Stage_Rival_Octa=Octoling battle level music (Octo Expansion)
Stage_Sennyu_NoVocal_Octa=Infiltration level music, no vocals (Octo Expansion)
Stage_Sennyu_Octa=Infiltration level music (Octo Expansion)
Stage_Sphere_Octa=Baller level music (Octo Expansion)
Stage_Start01_Octa=Level start music (Octo Expansion)
Stage_StrikeYoke=#9 party - Dedf1sh
Stage_StrikeYoke_Octa=#9 party - Dedf1sh (Octo Expansion)
Stage_ThinkMove_Octa=Puzzle level music, moving (Octo Expansion)
Stage_test01_Octa=Level music 1 (Octo Expansion)
Stage_test02_Octa=Level music 2 (Octo Expansion)
Stage_test03_Octa=Level music 3 (Octo Expansion)
Stage_think_Octa=Puzzle level music (Octo Expansion)
Sumisoae=Tide Goes Out - Marie
Tokimeki=Bomb Rush Blush - Callie
Tutorial=Tutorial music
Tutorial_system=Tutorial music, system
VS01_Gambit=Splattack! - Squid Squad (battle music from Splatoon 1)
VS03_Gambit=Seaskape - Squid Squad (battle music from Splatoon 1)
VS06_Gambit=Shellfie - Chirpy Chips (battle music from Splatoon 1)
VS07_Gambit=Split & Splat - Chirpy Chips (battle music from Splatoon 1)
VS08_Gambit=Hooked - Hightide Era (battle music from Splatoon 1)
VS09_Gambit=Sucker Punch - Hightide Era (battle music from Splatoon 1)
Versus01=Inkoming! - Wet Floor (battle music)
Versus02=Rip Entry - Wet Floor (battle music)
Versus03=Undertow - Wet Floor (battle music)
Versus04=Don't Slip - Wet Floor (battle music)
Versus05=Endolphin Surge - Wet Floor (battle music)
Versus06=Shipwreckin' - Bottom Feeders (battle music)
Versus07=Fins & Fiddles - Bottom Feeders (battle music)
Versus08=Seafoam Shanty - Bottom Feeders (battle music)
Versus09=Broken Coral - Ink Theory (battle music)
Versus10=Riptide Rupture - Ink Theory (battle music)
Versus11=Blitz It! - Chirpy Chips (battle music)
Versus12=Wave Prism - Chirpy Chips (battle music)
Versus13=Seasick - Diss-Pair (battle music)
Versus14=Kinetosis - Diss-Pair (battle music)
Versus15=Chopscrewey - SashiMori (battle music)
Versus16=Entropical - SashiMori (battle music)
VersusFes01=Ebb & Flow - Off the Hook (Splatfest battle)
VersusFes02=Acid Hues - Off the Hook (Splatfest battle)
VersusFes02_InGame=Acid Hues - Off the Hook (Splatfest battle, in-game version)
VersusFes03=Muck Warfare - Off the Hook (Splatfest battle)
VersusFes04_SC=Splatfest battle music 4 (SC)
VersusFes05_MB=Splatfest battle music 5 (MB)
VersusFes06_SKB=Splatfest battle music 6 (SKB)
VersusFes07_FOF=Splatfest battle music 7 (FOF)
VersusLast1Min_Fes_HL=Last minute, Splatfest (HL)
VersusLast1min=Now or Never! - Wet Floor (last minute)
VersusLast1min_Fes=Now or Never! - Off the Hook (last minute, Splatfest)
VersusLast1min_Fes_SC=Last minute, Splatfest (SC)
VersusResult_Fes_Lose=Party's Over - Off the Hook (Splatfest defeat)
VersusResult_Lose=Ink Another Day - Wet Floor (defeat)
VersusResult_Win=Turf Master - Wet Floor (victory)
VersusStartDemo=Battle intro
VersusStartDemo_Fes=Battle intro, Splatfest
VersusStartDemo_Fes02=Battle intro, Splatfest 2
VersusStartDemo_Fes03=Battle intro, Splatfest 3
World=Octo Canyon - Turquoise October (Hero Mode map)
World_1stTime_Demo=Low Tide (Octo Canyon, first visit)
)";

// the beginning of a name = what it is about. Without regard to capitals; what follows must begin a word.
const char* const kGroups = R"(
Abstract=Menu, abstract
ActionGuide=Action guide
AirShip=Airship
AoCBox=DLC box
100kHz_LFE=Low rumble, 100 kHz
LFE_Common=Low rumble
AlarmReliefSupplies=Supplies alarm
AllMarking=Everyone marked
Amb=Ambience
Amb_Warehouse=Walleye Warehouse, ambience
Ambi=Ambience
Ambi_Deli=Shifty Station, ambience
Ambi_LastFesDeli=Final Splatfest stage, ambience
Ambi_Kawa=Snapper Canal, ambience
Ambi_Line=MakoMart, ambience
Ambi_Office=Ancho-V Games, ambience
Ambi_Piller=Manta Maria, ambience
Ambi_Quarry=Piranha Pit, ambience
Ambi_Tunnel=Shellendorf Institute, ambience
Ambi_CentralStation=Central Station, ambience
AmiiboScript_E-DA=Marina, amiibo
AmiiboScript_Hime=Pearl, amiibo
Amiibo_TakoBoy=Octoling boy, amiibo
Amiibo_TakoGirl=Octoling girl, amiibo
Aori=Callie
AoriVoice=Callie, voice
AoriVoice_Random=Callie, voice
AquaBall=Baller
AreaGate=Area gate
AerialRing=Aerial ring
ArialRing=Aerial ring
Atarime=Cap'n Cuttlefish
AtarimeVoice=Cap'n Cuttlefish, voice
Athletic=Camp Triggerfish
AttractTarget=Grapplink
BakeryKing=Octo Oven
BakeryKing_Voice=Octo Oven, voice
BallBox=Ball box
BaseCampDoor=Central Station door
BaseCamp_Idol=Pearl and Marina at Central Station
BaseNoise=Ambience
BaseNoise_Nagasaki=Sturgeon Shipyard, ambience
BaseNoise_Plaza=Inkopolis Square, ambience
BaseNoise_PlazaFes=Inkopolis Square, Splatfest, ambience
BaseNoiseNear_Plaza=Inkopolis Square, ambience, near
BaseNoise_Unduck=Musselforge Fitness, ambience
BaseNoise_Upland=Inkblot Art Academy, ambience
BaseNoise_UplandNight=Inkblot Art Academy, ambience, night
BaseNoise_Venue=Starfish Mainstage, ambience
BaseNoise_Wave=Humpback Pump Track, ambience
BathTub=Bloblobber
BigBall=Big ball
BigLaserItem=Princess Cannon item
BlasterBulletHit=Blaster hit
BombFlower=Balloon Fish
BombLush=Bomb Launcher
BombPiyo=Fizzy Bomb
BombSearch=Autobomb
BombTako=Torpedo
BulletCurlingSearch=Curling Bomb
Bomber=Steelhead
Bomer=Steelhead
BossCmn=Boss
BossCommon=Boss
BossCmnOctaLeg=Boss, tentacle
BossKettle=Boss Kettle
BubbleStandBy=Bubble standby
Bukichi=Sheldon
BulletHit=Hit
BulletBombDevilBomb=Devil bomb
BulletEnemyBubble=Enemy bubble
BulletMissilePosition=Tenta Missiles
BulletWashtub=Explosher
Carousel=Wahoo World
CarouselBridge=Wahoo World, bridge
CarouselJetCoaster=Wahoo World, roller coaster
ChargeLight=Bamboozler
ChargeShotQuick=Squiffer
ChargeShotLong=E-liter
Charge=Charger
ChargeShotBeep=Charger, shot beep
ChargerBulletHit=Charger hit
ChargerKeeper=Goo Tuber
ChatRoom=Chat room
CheckPoint=Checkpoint
Clam=Clam Blitz, clam
ClamHounou=Clam Blitz, clam scored
ClamGet=Clam Blitz, clam picked up
GoldenClam=Clam Blitz, power clam
GoldenClamHounou=Clam Blitz, power clam scored
VictoryClamBasket=Clam Blitz, basket
Cleaner=Flooder
MegaCleaner=Big Flooder
BlitzOcta_MegaCleanerBT=Big Flooder
CmnLyt=Menu
CmnUI=Menu
CocoNuts=Coconuts
ColorCone=Traffic cone
CommonSplash=Splash
CommonWaterFall=Waterfall
Conductor=C.Q. Cumber
ConductorVoice=C.Q. Cumber, voice
Coop=Salmon Run
CoopCommandar=Mr. Grizz
CoopCommandar_Vo=Mr. Grizz, voice
CoopCommandar_Vib=Mr. Grizz, rumble
CoopDozer=Griller
CoopFloat=Salmon Run, life ring
CoopGatya=Salmon Run, reward capsule
CoopLyt=Salmon Run menu
CoopVase=Salmon Run, cannon
Count=Countdown
Court=Goby Arena
CstLyt=Equipment menu
Curlling=Curling Bomb
CurllingBomb=Curling Bomb
CurllingTimer=Curling Bomb
Customize=Equipment
DENWA=Telephone
DENWA_Voice=Telephone, voice
DashPanel=Dash Track
DeadBubble=Splatted, bubbles
DeadSplash=Splatted, splash
DeadSteam=Splatted, steam
DefenceGoal=Defense goal
Deli=Shifty Station
Demo_BaseCampIdol=Central Station cutscene, Pearl and Marina
Demo_CentralStation=Central Station cutscene
Demo_LastBoss=Final battle cutscene
Demo_LastBossVictory=Final battle cutscene, victory
Demo_SketchAgent=Cutscene, sketch of agent
Demo=Cutscene
DenDenGear=Sheldrone, gear
Devil=Devil
Ditch=The Reef
Diver=Octodiver
DownPour=Ballpoint Splatling
E-DABomb=Marina's bomb
VssE-DABomb=Marina's bomb (VS)
E-DA=Marina
Iida=Marina
Eby=Craymond
Eby_Vo=Craymond, voice
EnemyBall=Octoballer
EnemyCharge=Octosniper
EnemyCharge_Voice=Octosniper, voice
EnemyCupTwin=Flyfish
EnemyCupTwins=Flyfish
EnemyFlyer=Enemy flyer
EnemyKomori=Drizzler
EnemyMud=Enemy in mud
EnemyMudFoot=Enemy in mud, step
EnemyShield=Scrapper
EnemySnake=Steel Eel
EnemySpinner=Enemy splatling
EnemySpinner_Voice=Enemy splatling, voice
EnemyStamp=Octostamp
EnemyTako=Octarian
EnemyTakoVoice=Octarian, voice
EnemyTower=Stinger
Enemy_SakelienGeyser=Goldie
Enemy_Coop=Salmonid
Env=Ambience
Env_HangedKing=Octo Shower, ambience
Env_StampKingDeco=Neo Octostomp, ambience
Env_Msn=Hero Mode, ambience
FestAnnounceCmn=Splatfest announcement
FestResult=Splatfest results
FinalFest=Final Splatfest
FinalFes=Final Splatfest
FinalFestDeli=Final Splatfest stage
LastFestIdolVehicle=Final Splatfest, Pearl and Marina's vehicle
LastFest=Final Splatfest
Flag=Flag
FlyingHohei=Flying Octotrooper
FlyingHoheiMother=Flying Octotrooper, carrier
FootRun=Footsteps, running
FootRunL=Footsteps, running, left
FootRunR=Footsteps, running, right
FootStep=Footsteps
FootJet=Foot, jump
FootUp=Footsteps, pushing off
FootUpL=Footsteps, pushing off, left
FootUpR=Footsteps, pushing off, right
Fukuya=Jelfonzo
FukuyaVo=Jelfonzo, voice
GachiArea=Splat Zones
GachiHoko=Rainmaker
GachiYagura=Tower Control
GachiMeter=Ranked gauge
GachiState=Ranked Battle
OctaYagura=Tower (Octo Expansion)
Gatling=Splatling
GatlingMotor=Splatling, motor
GatlingMotorStandard=Heavy Splatling, motor
GatlingMotorHeavy=Hydra Splatling, motor
GatlingMotorQuick=Mini Splatling, motor
Geyser=Gusher
GeyserAuto=Automatic Gusher
GlassBroken=Glass breaking
GoalOcta=Goal (Octo Expansion)
GoldenIkura=Golden Egg
manyGoldenikura=Many Golden Eggs
aLotOfGoldenIkura=A lot of Golden Eggs
GrindRail=Inkrail grinding
GrooveFullPower=Splatfest full power
Gusoku=Iso Padre
Gusoku_Voice=Iso Padre, voice
HangedKing=Octo Shower
Hime=Pearl
HimeRadio=Pearl, radio
Hime_TalkRandom=Pearl, talking
Hime_RadioTalkRandom=Pearl, radio, talking
Iida_TalkRandom=Marina, talking
Iida_RadioTalkRandom=Marina, radio, talking
Hohei=Octotrooper
HoheiBark=Octotrooper, voice
Hohei_bark=Octotrooper, voice
Hotaru=Marie
HotaruVoice=Marie, voice
HotaruVoice_Random=Marie, voice
IdolAVoice=Callie, singing voice
IdolHVoice=Marie, singing voice
Idol_News=Inkopolis News
IkuraBank=Egg basket
Ikura=Power Egg
salmonikura=Power Egg, Salmon Run
ika_jump=Squid jumping
ika_swim=Squid swimming
InkArmor=Ink Armor
InkBar=Ink bar
InkDive=Diving into ink
InkLaserOcta=Ink laser (Octo Expansion)
InkRail=Inkrail
VssInkRail=Inkrail (VS)
inkHit=Ink hit
ItemArmor=Armor item
JetPack=Inkjet
Jerry=Jellyfish
JingiGet=Thang found
Jingle=Jingle
JudgeJr=Li'l Judd
Judge=Judd
JudgeVoice=Judd, voice
JumpFlag=Squid Beakon
JumpFlag_RadioVoice=Squid Beakon, radio voice
JumpPanel=Bounce Pad
Kamaboko=Mem cake
Kawa=Snapper Canal
KawaAmbi=Snapper Canal, ambience
Kettle=Kettle
KeyOcta=Key (Octo Expansion)
Kumasan=Mr. Grizz
Kumasan_LaughVoice=Mr. Grizz, laugh
LastBoss=Final battle
LastBossStageUFO=Final boss, flying saucer
LastBossIdolVehicle=Final boss, idols' vehicle
LastKing=DJ Octavio
RailKing=DJ Octavio
LastKing_Takoyaki=DJ Octavio, takoyaki
LbyLyt=Lobby menu
LbyLyt_Local=Lobby menu, local play
LbyLyt_League=Lobby menu, League Battle
LbyLyt_PassBtn=Lobby menu, password button
Lft_DeliScale=Shifty Station, scales
Lift=Lift
LftNet=Net lift
Lift_LastBoss=Final battle, lift
Lift_Zeep=Jeep
LineStartDemo=MakoMart, intro
Locker=Locker
MG_IkaJump=Squid Jump
MagnumLauncher=Magnum launcher
Maze=Kelp Dome
MiniMap=Map
Minigame=Squid Beatz
Minigame_AmiiboIda=Squid Beatz, Marina amiibo
Mirror=Skipper Pavilion
MissilePosition=Tenta Missiles
MissilePositionVS=Tenta Missiles (VS)
MissileTakopter=Missile Octocopter
Mission=Hero Mode
MissionEnd=Mission complete
Miura=Flow
Miura_Vo=Flow, voice
Miura_VoHi=Flow, voice, high
Miura_Release_Eby=Flow lets go of Craymond
MotorTrain=Motor train
Nagasaki=Sturgeon Shipyard
Nakasu=New Albacore Hotel
Namaco=C.Q. Cumber
Namazu=Zapfish
Obj_BigNamazu=Great Zapfish
News=News
NormalShotGravity=.52 Gal, shot
NormalShotLong=Jet Squelcher, shot
NpcShopWeapon=Ammo Knights, weapon
NpcVoice_ShopTalk=Shopkeeper, voice
OCTA_Map=Metro map
OCTA_Cmn=Octo Expansion menu
OCT_WeaponSelect=Octo Expansion, weapon choice
Octa_MapChatLog=Metro map, chat log
Octa_MapMemory=Metro map, mem cakes
OctaUI=Octo Expansion menu
Octa_Dresser=Octo Expansion, equipper
Octa_Ambi=Octo Expansion, ambience
OctaFirst=Octo Expansion, first
Octa_TicketGate=Deepsea Metro, ticket gate
OctaTransferNoise=Octo Expansion, signal noise
Office=Ancho-V Games
OpeningFest=Splatfest opening
PaintLift=Ink lift
Patroller=Octoseeker
PassengerA=Metro passenger A
PassengerB=Metro passenger B
PassengerC=Metro passenger C
PassengerD=Metro passenger D
PassengerF=Metro passenger F
PassengerG=Metro passenger G
PassengerH=Metro passenger H
PassengerI=Metro passenger I
PassengerJ=Metro passenger J
Pigion=Pigeon
Piller=Manta Maria
PlBrush=Brush
PlRoller=Roller
PlRoller_Hunter=Flingza Roller
PlRollerBig=Dynamo Roller
PlayerDressUp=Player, trying on gear
PlayerMake=Character creation
PlayerMakeOcta=Character creation (Octo Expansion)
PlayerMission=Player, mission
PlayerOcta=Agent 8
PlayerWeaponRoller=Roller
Plaza=Inkopolis Square
Plaza_Fes=Inkopolis Square, Splatfest
PlazaStallEffect=Crusty Sean's food truck
PlzLyt=Inkopolis Square menu
PlzLyt_Fes=Splatfest menu
Plz_GearDetail=Gear details
PointSensor=Point Sensor
PoisonFog=Toxic Mist
PoisonDamaged=Hurt by Toxic Mist
PropellerLift=Propeller lift
PsylliumRespawner=Glow stick respawner
Puncher=Mothership
Quarry=Piranha Pit
RewardMeter=Reward gauge
RivalA=Octoling A
RivalAVoice=Octoling A, voice
RivalB=Octoling B
RivalBVoice=Octoling B, voice
Rob=Crusty Sean
RobVoice=Crusty Sean, voice
RoboBomb=Autobomb
RollerKing=Octo Samurai
RollerKing_V=Octo Samurai, voice
RollerKing_VDemo=Octo Samurai, voice, cutscene
RollingBlock=Rolonium
SakeDiver=Maws
SakeGolden=Goldie
SakeGolden_Voice=Goldie, voice
Sake=Salmonid
Sakecopter=Chinook
SakecopterBox=Chinook, crate
Sakelien=Salmonid
Sakelien_Voice=Salmonid, voice
SakelienLarge=Cohock
SalmonIkura=Power Egg, Salmon Run
SeaGull=Seagull
seagull=Seagull
SenpaiCannon=Princess Cannon
Senpai=Princess Cannon
Serein=Nautilus
Shake=Salmon Run stage
ShakeLift=Salmonid Smokeyard
ShakeShip=Marooner's Bay
Shakeup=Spawning Grounds
ShellFish=Shellfish
Shield=Splash Wall
Shigani=Bisk
Shigani_Vo=Bisk, voice
Shoes_Hit=Shoes hitting
ShootingAirBall=Shooting range, balloon
ShootingBox=Crate
ShopLyt=Shop menu
Shop_Rotate=Shop, turning
ShotExplosion=Blaster, explosion
ShotExplosion_Nova=Luna Blaster, explosion
ShotExplosion_Rapid=Rapid Blaster, explosion
ShrLyt=Shooting range menu
SighterTarget=Shooting range target
SighterTarget_Tako=Octarian target
SkateBoard=Skateboard
SmallHelicopter=Small helicopter
SpBubble=Bubble Blower
SpCloud=Ink Storm
SpCloudBall=Ink Storm, ball
RainCloud=Ink Storm
Damage_RainCloud=Hurt by Ink Storm
SpMissile=Tenta Missiles
SpStamp=Ultra Stamp
SpecimenKit=Octo Expansion, self-destruct pack
Spiky=Murch
Spiky_Vo=Murch, voice
Spiky_Vo_Phone=Murch, voice on the phone
Decide_SpikeyTell=Murch, call
Sponge=Sponge
Spray=Shooter, shot
SprayShort=Shooter, shot, short
Splinkler=Sprinkler
StampBig=Octostamp DX
StampKing=Octostomp
StampKing_Voice=Octostomp, voice
StampKingDeco=Neo Octostomp
StampKingDeco_Voice=Neo Octostomp, voice
StampKingDecoOcta=Neo Octostomp (Octo Expansion)
StampKingDecoOcta_Voice=Neo Octostomp, voice (Octo Expansion)
SuperBall=Booyah Bomb
SuperLanding=Splashdown
SuperShot=Rainmaker shot
SwitchPaint=Ink switch
SwitchPaintTimer=Ink switch, timer
SwitchPaintToggle=Ink switch, toggle
SwitchShock=Ball switch
StepSwitch=Step switch
TakoBomb=Torpedo
TakoBoost=Octarian boost
TakoCommon=Octarian
TakoDozer=Octo bulldozer
TakoStrike=Octo strike
TakoStrikeOcta=Octo strike (Octo Expansion)
TakoVoice=Octarian, voice
TakoVoiceDead=Octarian, voice, splatted
Tako=Octarian
Takolien=Octarian shield
Takolien_ShieldBreak=Octarian shield, break
Takopter=Octocopter
Takoashi=Tentacle
TakowasaVoice=DJ Octavio, voice
Tamahiroi=Snatcher
Tamahiroi_Voice=Snatcher, voice
TankEmpty=Ink tank, empty
TankRest=Ink tank, left
Ticket=Ticket
ToHuman=Changing into a kid
ToSquid=Changing into a squid
TrapBurst=Ink Mine
Tunnel=Shellendorf Institute
TunnelStartDemo=Shellendorf Institute, intro
Tuzura=Moray Towers
Twins=Dualies
TwinsJet=Dualies, dodge roll
TwinsJetJet=Dualies, dodge roll
TwinsGallonJetJet=Glooga Dualies, dodge roll
TwinsShortJetJet=Dapple Dualies, dodge roll
TwinsStepperJetJet=Tetra Dualies, dodge roll
TwinsDual=Dualie Squelchers
TwinsGallon=Glooga Dualies
TwinsShort=Dapple Dualies
TwinsStepper=Tetra Dualies
Udemae=Rank
Umbrella=Brella
UmbrellaCompact=Undercover Brella
UmbrellaWide=Tenta Brella
UI_Custmize=Equipment menu
UI_Body_VS_Result=Battle results
UpDown=Arowana Mall
Upland=Inkblot Art Academy
VBall=8-ball
VBallBingo=8-ball bingo
VBallSwitchRing=8-ball switch
VBallDashRing=8-ball dash ring
VBallShockAbsorber=8-ball cushion
VOctoBoy=Octoling boy, voice
VOctoGirl=Octoling girl, voice
VoiceF=Inkling girl, voice
VoiceM=Inkling boy, voice
VoiceMdamage=Inkling boy, voice, hurt
VendingMachine=Vending machine
Voice_TaruTaru=Voice, tarutaru
Voice_TaruTaruHi=Voice, tarutaru, high
Washtub=Explosher
WaterCutter=Sting Ray
WaterCutterTank=Sting Ray, tank
WdmLyt=Hero Mode menu
WdmLyt_GetKomonjo=Hero Mode menu, Sunken Scroll found
Wind_World=Octo Canyon, wind
WoodBox=Wooden crate
ZLZR=ZL and ZR
Zanki=Lives left
Zenmetsu=Whole team splatted
ZenmetsuKouhan=Whole team splatted, second part
jetEject=Super Jump, takeoff
jetpackwarn=Inkjet, warning
judgeFootnote=Judd, step
littleBird=Little bird
rc_=Shooting range
spMissile=Tenta Missiles
touchComeOn=Touch, This way!
ufo=Flying saucer
gb_Wind=Wind
bellcmp=Bell
getItemcmp=Item found
RogPointOcta=Hacking point (Octo Expansion)
office_PCfan=Ancho-V Games: PC fan
Player_CoopFloat=Salmon Run, life ring
Player_PoisonFog=Toxic Mist, player
airshot=Empty shot
damageInk=Damage from ink
)";

// word = word; nothing after "=": left out
const char* const kWords = R"(
cmp=
eq=
mix=
merged=
mono=
me=
ver=version
ed=end
st=start
lv=level
lp=loop
ambi=ambience
amb=ambience
env=ambience
trg=one-shot
triger=trigger
oneshot=one-shot
noloop=no loop
rev=reverb
hi=high
lo=low
hpf=high-pass
lpf=low-pass
vo=voice
vib=rumble
dead=death
die=defeat
death=death
nice=Booyah!
comeon=This way!
help=Help!
chanse=chance
soul=ghost
fes=Splatfest
fest=Splatfest
coop=Salmon Run
vs=versus
vss=(VS)
bgm=music
ikura=Power Egg
hounou=delivered
kumasan=Mr. Grizz
hime=Pearl
iida=Marina
aori=Callie
hotaru=Marie
tako=Octarian
takopter=Octocopter
hohei=Octotrooper
octa=Octo Expansion
rival=Octoling
rob=Crusty Sean
jerry=jellyfish
opposit=opponent
brust=burst
breal=break
bycicle=bicycle
muzzule=muzzle
nabe=pot
houdai=cannon
umb=umbrella
grd=ground
kuchi=mouth
paku=snap
shawer=shower
uragaeri=flips over
ura=flips
gaeri=over
souten=reload
fureai=touch
obj=object
dec=decrease
inc=increase
decide=confirm
btn=button
lyt=menu
msn=mission
ng=refused
cansel=cancel
alart=alert
soner=sonar
idoling=idling
appear=appears
disappear=disappears
vanish=vanishes
nd=
inf=enemy ink
reduce=reduced
dammy=dummy
norma=quota
kamaboko=mem cake
buki=weapon
teto=Tetra
gobogobo=gurgle
kishimi=creak
kacha=click
ween=whirr
baki=crack
karakara=rattle
jarajara=rattle
garagara=rattle
shishiodoshi=bamboo fountain
nightbug=night insects
shiokara=dragonfly
bugs=insects
rakuseki=rockfall
shirts=clothes
komonjo=Sunken Scroll
launchar=launcher
arrivel=arrival
mortor=mortar
bound=bounce
startdemo=intro
demo=cutscene
clearby=clear by
getby=get by
downpre=down, before
reguler=regular
dessert=desert
buble=bubble
cis=C#
dis=D#
elec=electric
calc=calculation
comp=complete
ui=UI
cmn=
fl=
)";

const char* const kVoiceWords = R"(
dead=splatted
death=splatted
defeat=splats someone
find=spots you
lost=loses you
jet=super jump
damage=hurt
damaged=hurt
)";

struct Words {
    std::unordered_map<string, string> songs, words, voice;
    std::vector<std::pair<string, string>> groups;   // (small letters; the longest first)
};
string low(const string& s) { string o = s; for (char& c : o) c = (char)tolower((unsigned char)c); return o; }
template <class F> void lines(const char* p, F f) {
    while (*p) {
        const char* e = strchr(p, '\n');
        const string l(p, e ? (size_t)(e - p) : strlen(p));
        if (const size_t q = l.find('='); q != string::npos) f(l.substr(0, q), l.substr(q + 1));
        if (!e) break;
        p = e + 1;
    }
}
const Words& words() {
    static const Words w = [] {
        Words x;
        lines(kSongs, [&](const string& a, const string& b) { x.songs[low(a)] = b; });
        lines(kWords, [&](const string& a, const string& b) { x.words[a] = b; });
        lines(kVoiceWords, [&](const string& a, const string& b) { x.voice[a] = b; });
        lines(kGroups, [&](const string& a, const string& b) { x.groups.push_back({low(a), b}); });
        std::stable_sort(x.groups.begin(), x.groups.end(), [](auto& a, auto& b) { return a.first.size() > b.first.size(); });
        return x;
    }();
    return w;
}
bool cut_end(string& s, const char* end) {
    const size_t n = strlen(end);
    if (s.size() <= n || low(s.substr(s.size() - n)) != low(end)) return false;
    s.resize(s.size() - n);
    return true;
}
// "DoorClose03" -> "Door", "Close", "03"; "1stTime" -> "1st", "Time"; "VSResult" -> "VS", "Result"
std::vector<string> split(const string& s) {
    std::vector<string> o;
    const auto up = [&](size_t i) { return i < s.size() && isupper((unsigned char)s[i]); };
    const auto lw = [&](size_t i) { return i < s.size() && islower((unsigned char)s[i]); };
    const auto dg = [&](size_t i) { return i < s.size() && isdigit((unsigned char)s[i]); };
    for (size_t i = 0; i < s.size();) {
        size_t e = i;
        if (dg(i)) {
            while (dg(e)) e++;
            const string t = low(s.substr(e, 2));
            if ((t == "st" || t == "nd" || t == "rd" || t == "th") && !lw(e + 2)) e += 2;
        } else if (lw(i)) while (lw(e)) e++;
        else if (up(i)) {
            e++;
            if (lw(e)) while (lw(e)) e++;
            else while (up(e) && !lw(e + 1)) e++;
        } else { i++; continue; }
        o.push_back(s.substr(i, e - i));
        i = e;
    }
    return o;
}
string make(const string& name) {
    const Words& w = words();
    string rest = name, group, after;
    if (low(rest.substr(0, 5)) == "strm_") {
        rest.erase(0, 5);
        if (const auto s = w.songs.find(low(rest)); s != w.songs.end()) return s->second;
        const bool beatz = cut_end(rest, "_Minigame"), lcp = !beatz && cut_end(rest, "_LCP");
        if (const auto s = w.songs.find(low(rest)); s != w.songs.end()) {
            string t = s->second;
            if (const size_t p = t.find(" ("); beatz && p != string::npos && p > t.find(" - ")) t.resize(p);   // (not where it plays)
            return t + (beatz ? " (Squid Beatz)" : lcp ? " (LCP)" : "");
        }
        group = "Music";
    }
    if (cut_end(rest, "_Octa")) after = " (Octo Expansion)";
    if (group.empty()) {
        const string l = low(rest);
        for (auto& [p, t] : w.groups) {
            if (l.compare(0, p.size(), p)) continue;
            if (l.size() > p.size() && p.back() != '_' && islower((unsigned char)rest[p.size()])) continue;   // (in the middle of a word)
            group = t;
            rest.erase(0, p.size());
            break;
        }
    }
    for (auto [a, b] : {std::pair{"DisAppear", "Disappear"}, {"StartDemo", "Startdemo"}, {"JaraJara", "Jarajara"}, {"ComeOn", "Comeon"}, {"MoveMe", "Move"}})
        if (const size_t q = rest.find(a); q != string::npos) rest.replace(q, strlen(a), b);
    const bool voice = group.find("voice") != string::npos;
    string t;
    for (const string& x : split(rest)) {
        string v;
        if (isdigit((unsigned char)x[0])) { v = x; while (v.size() > 1 && v[0] == '0') v.erase(0, 1); }
        else if (const auto o = w.voice.find(low(x)); voice && o != w.voice.end()) v = o->second;
        else if (const auto f = w.words.find(low(x)); f != w.words.end()) v = f->second;
        else v = x.size() > 1 && std::all_of(x.begin(), x.end(), [](unsigned char c) { return isupper(c); }) ? x : x.size() == 1 ? string(1, (char)toupper((unsigned char)x[0])) : low(x);
        if (!v.empty()) t += (t.empty() ? "" : " ") + v;
    }
    string o = group.empty() ? t : t.empty() ? group : group + (isdigit((unsigned char)t[0]) ? " " : ": ") + t;
    o += after;
    if (o.empty()) return name;
    o[0] = (char)toupper((unsigned char)o[0]);
    return o;
}
string squeeze(const string& s) { string o; for (unsigned char c : s) if (isalnum(c) || c >= 0x80) o += (char)tolower(c); return o; }
}  // namespace

const string& sound_title(const string& name) {
    static std::unordered_map<string, string> known;
    const auto i = known.find(name);
    return i != known.end() ? i->second : known.emplace(name, make(name)).first->second;
}
SoundSearch::SoundSearch(const string& query) {
    string w;
    for (char c : query + " ") {
        if (c != ' ') { w += (char)tolower((unsigned char)c); continue; }
        if (!w.empty()) words.push_back(w);
        w.clear();
    }
}
bool SoundSearch::operator()(const string& name) const {
    if (words.empty()) return true;
    const string& t = sound_title(name);
    const string all = low(t) + "\n" + low(name) + "\n" + squeeze(t);
    return std::all_of(words.begin(), words.end(), [&](const string& w) { return all.find(w) != string::npos; });
}
