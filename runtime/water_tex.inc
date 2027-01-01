// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// The game's water textures. Water repeats one small wave picture over its whole surface and counts on the console's plain filtering to blur it in the
// distance. With texture filtering raised, every repeat stays sharp and the water shows as tiles. So these keep the game's own level, whatever
// anisotropic_filtering says, as in mkw-recomp (vk_tex_water.c). Their samplers look like any other, so the textures are known by their first bytes.
// The list is made by tools/dev/water_textures.py. Included by both renderers (nvn/vk/vk_tex.c, gpu_gl.c)
#include <stdint.h>
#include <string.h>
#define WATER_HASHED 16384u
static const struct { uint64_t hash; uint16_t w, h; } k_water[] = {
// begin
    {0x8dc16ccfb390a45cull, 128, 128},   // bd04_lake00_flw
    {0xb5f297854150802eull, 256, 256},   // bd04_lake00_msk
    {0x993de6769aefc131ull, 512, 512},   // bd04_lake00_nml
    {0xb7e08ab8ea803a5eull, 512, 512},   // bd04_wave00_msk, mg0504_wave_alb, mg0703_water_color00, mg0912_cmm_water_color00
    {0x12483199c5c899adull, 512, 512},   // bd05_water00_flw
    {0x1ea9d869c24ca5ceull, 256, 256},   // bd05_water00_hgt
    {0x23cc65b54258a10eull, 512, 512},   // bd05_water00_nml
    {0x84158536781bfdd8ull, 512, 512},   // bd06_water_nml, menu00_fountain_water_nml
    {0x3cbc77f9e86e12acull, 512, 512},   // ca01_water_00_flo, mg1403_water_00_flo
    {0x6b51b8e6605f8622ull, 512, 512},   // ca01_water_00_pack_00
    {0x327e6d46187a872aull, 256, 128},   // ca01_water_fall_00_alb
    {0x2a6934c1b22af2c2ull, 256, 128},   // ca01_water_fall_00_nml
    {0x6cc6b77f0c8c3974ull, 512, 256},   // ca01_white_wave_00_alb
    {0x137e18d02c313369ull, 512, 512},   // cmm_Water00_01, mg0111_water00_01_nml, mg0112_water00_nml, mg0113_water00_01_nml, mg0115_water00_01_nml, mg0205_water00_pack00, mg0307_bg_water00_nml, mg0703_water00_pack00, mg0801_wave00_nml, mg0912_water00_pack00, mg1601_wave00_nml, mg1605_water00_01_nml, mg1703_water00_nml, mgm04_wave00_nml, mgmet_water00_pack00
    {0x769e4222c64f3ea1ull, 512, 512},   // kb10_water_00_nml, mg0504_water_nml, mg0908_water00_nml, mg1803_Water00_01
    {0xfc1736091a8ec6a1ull, 512, 512},   // kb10_wave_00_alb, mg0112_water_color
    {0xa3095cf7dc7930a5ull, 512, 512},   // menu00_fountain_water_falling_nml
    {0x347b3cabb242c896ull, 1024, 1024},   // menu00_water_mask_mask
    {0x89080750f2780d33ull, 512, 512},   // menu01_water_color_mask
    {0xbe529d8ad42afa20ull, 512, 512},   // menu01_water_color_mask
    {0xc2fd4f69066b74b4ull, 512, 512},   // mg0101_water00_color00, mg0101_water_color, mg0111_water_color, mg0113_water_color, mg1601_water00_msk, mgm04_water00_msk, mgm05_water00_msk, pp00_water_color
    {0x025bff8ce12ac628ull, 512, 256},   // mg0101_water_color_area
    {0x302419e0e61cc880ull, 512, 256},   // mg0101_water_color_mask
    {0x0353e53c73c2454eull, 512, 256},   // mg0101_water_flw
    {0xaae373c68108dfafull, 128, 128},   // mg0101_waterfall00_color00_area
    {0xf15d6f6cc9300a66ull, 128, 128},   // mg0101_waterfall00_dp01_color00_area
    {0xef386ed578c222b7ull, 128, 128},   // mg0101_waterfall00_dp_color00_area
    {0x782f1a50f117af9cull, 128, 128},   // mg0101_waterfall00_op_color00_area
    {0x5a34c0b200fcd7b1ull, 512, 512},   // mg0108_wave_00
    {0x7e8cc0a820559c93ull, 512, 512},   // mg0108_wave_01
    {0x167ab45dcb4da4c6ull, 512, 512},   // mg0108_wave_02
    {0x845ff353efcb2e34ull, 512, 512},   // mg0108_wave_03
    {0x30bfa94c3ecb68d8ull, 256, 256},   // mg0111_water_00_flw
    {0x2099088e0b74be35ull, 256, 256},   // mg0111_water_01_flw
    {0xfb89921953ab6309ull, 1024, 1024},   // mg0112_water01_nml, mg1601_wave01_nml, mgm04_ocean01
    {0x80471f7db68b3444ull, 512, 512},   // mg0112_water02_nml, mg0908_water01_nml, mg1703_ocean00_nml, mgmet_ocean00_nml, ocean00_nml
    {0x77bda43b7f36d9f6ull, 128, 128},   // mg0113_sea_flw
    {0x526b6ecfdc71252bull, 256, 256},   // mg0113_wave00
    {0xe39d4eaea88788cdull, 512, 512},   // mg0113_wave01_alb
    {0x792f29906aba625full, 1024, 1024},   // mg0113_wave02_nml
    {0xbbf924a98ac9bbabull, 512, 256},   // mg0115_water_color_area_alb
    {0x2632696421c5a4a1ull, 1024, 1024},   // mg0115_wave00_alb
    {0xf72fe960852cc1d0ull, 512, 512},   // mg0115_wave00_nml
    {0x129e004bf259042aull, 256, 256},   // mg0115_wave00_rgh
    {0xbeee2143ab677941ull, 512, 512},   // mg0205_water00_flo, mgmet_water00_flo
    {0x960f37e2526ad299ull, 512, 512},   // mg0307_bg_water00_alb
    {0x5b732bf900acb35eull, 256, 256},   // mg0307_bg_water00_mask
    {0xeede6605065a9d2full, 512, 512},   // mg0307_bg_water_color, mg0908_water00_color
    {0x033df05d1a4abb38ull, 512, 512},   // mg0504_water_caustics, mg0908_water00_caustics
    {0x5983782c70d9e1d2ull, 1024, 1024},   // mg0504_wave_mask
    {0xea70b020527e3dccull, 256, 256},   // mg0505_water00_nml
    {0xb11225e068a4be07ull, 1024, 1024},   // mg0509_ocean00_flw
    {0x8009fa33fcc9dd3eull, 1024, 1024},   // mg0509_ocean00_nml
    {0xb2893ae820ba674eull, 512, 512},   // mg0509_waterfall_alb
    {0x2c6d348d0fb275d9ull, 512, 512},   // mg0509_waterfall_nml, pp00_waterfall_nml
    {0x6472abd978995eabull, 512, 512},   // mg0509_wave00_alb, pp00_wave00_alb
    {0x10642bfab50ba6bbull, 256, 1024},   // mg0703_far_waterfall00_alb
    {0xa2d3bfd387813837ull, 128, 512},   // mg0703_far_waterfall00_nml
    {0xd16d7103a2f33558ull, 256, 256},   // mg0703_river00_nml
    {0xf71a950288bfe99dull, 512, 512},   // mg0703_water00_alb
    {0x1ab5c762dbd9cb76ull, 1024, 1024},   // mg0703_water00_area
    {0xfbf9a75eb8aeaaddull, 512, 512},   // mg0703_water02_area
    {0xcdac173c3bf55aa9ull, 256, 256},   // mg0801_wave01_nml, mgm02_wave01_nml
    {0x7493c8b0fcbaad29ull, 128, 128},   // mg0801_wave02_nml, mgm02_wave02_nml
    {0x885a871ab1e97066ull, 512, 512},   // mg0801_wave03_alb, mgm02_wave03_alb
    {0x94158f5c66b6b90eull, 256, 256},   // mg0801_wave04_alb
    {0x40411d35db194128ull, 512, 512},   // mg0906_particle_water_msk
    {0x5eaca056c91a2a37ull, 512, 512},   // mg0906_water_flowmap
    {0xb6131a04678e170eull, 512, 512},   // mg0906_water_nml
    {0xbb64620e9f74f5a6ull, 512, 512},   // mg0908_st00_water00_color_area
    {0xd30f7c103adbdbf8ull, 256, 256},   // mg0908_st00_water00_sdw_mask
    {0xb78670d915f2d2abull, 512, 512},   // mg0908_st01_water00_color_area
    {0xb10a1a1d3a0f30f8ull, 256, 256},   // mg0908_st01_water00_sdw_mask
    {0xe6e07ee0440dfc8eull, 256, 256},   // mg0908_st02_water00_sdw_mask
    {0x8701a2d4bdd8a493ull, 256, 256},   // mg0908_st03_water00_color_area
    {0x41a6939100d2fcabull, 256, 256},   // mg0908_st03_water00_sdw_mask
    {0x678864d53034c202ull, 512, 512},   // mg0908_water00_color_area
    {0x37b24d7e643355e4ull, 512, 512},   // mg0908_water00_sdw_mask
    {0x9e8df35dd64a78dcull, 512, 512},   // mg0910_mg03_sea_hue_msk
    {0x02e90c134c80866cull, 512, 512},   // mg0910_mg03_sea_msk_alb
    {0x2bb8a14bea123f27ull, 512, 512},   // mg0910_mg03_sea_nml, mg1412_sea00_nml
    {0x7489bb486a5bcc37ull, 512, 512},   // mg0910_mg03_wave00_alb
    {0xd3478f3c2e43b421ull, 512, 512},   // mg0912_water00_flw
    {0x6edbb618c51ae6dfull, 512, 512},   // mg0912_water00_nml
    {0x81506a980772903dull, 512, 512},   // mg1302_water_00_flo
    {0x91dea2bda2bd605full, 512, 512},   // mg1302_water_00_pack_00
    {0xdf4b3ea2cadaf2f3ull, 512, 512},   // mg1403_water_00_pack_00
    {0xe2d78faa4fec4c5dull, 256, 256},   // mg1403_water_00_pack_00, mg1404_st02_water_00_pack_00, mg1408_water_00_pack_00
    {0x707b71e4c8240dccull, 256, 256},   // mg1404_wave00_alb
    {0x74765bd494b249ddull, 512, 512},   // mg1405_water00_alb
    {0xacdb1daf9f70a75eull, 128, 128},   // mg1405_water00_nml
    {0x35f480fbde4ff64eull, 512, 512},   // mg1405_water01_alb
    {0x3fbf8fc3bde8dd38ull, 512, 512},   // mg1405_water_00_flo
    {0x8600ae3c80479ca4ull, 512, 512},   // mg1405_wave00_nml, mg1801_wave00_nml
    {0x417696f6d4092bdcull, 512, 512},   // mg1412_wave00_alb, mgmet_wave00_alb
    {0xdf666a28c82b76bfull, 16, 1024},   // mg1412_wave00_msk
    {0x69495333ac633c4cull, 512, 512},   // mg1601_sea00_alb
    {0xe8e88520f21c3024ull, 256, 256},   // mg1601_sea00_rgh
    {0xbdd48d8976fbec40ull, 256, 256},   // mg1601_sea01_msk
    {0x84bf2dc183be5f1dull, 512, 512},   // mg1605_water_00_flw
    {0x2ef4025baca2b844ull, 1024, 1024},   // mg1703_sea01_alb
    {0x585c573258f6e92full, 512, 512},   // mg1703_whitewave_alb
    {0xd763457b8d5de896ull, 512, 512},   // mg1703_whitewave_flw
    {0x57754916e70c01d9ull, 512, 512},   // mg1703_whitewavewater_alb
    {0xbc0328ddd0070ee2ull, 512, 512},   // mg1801_water01_alb
    {0x690ba8b8c9132a7bull, 512, 512},   // mg1801_water_00_flo
    {0x4b94c5f93d2a268full, 256, 256},   // mg1801_wave01_alb
    {0x41cb82ab1a2ce244ull, 256, 128},   // mg1802_t_sea_hi_alb
    {0xbf23504cb6c35e7full, 256, 128},   // mg1802_t_sea_sdw_alb
    {0x55101415cfd6d145ull, 512, 512},   // mg1802_water00_nml, mg1806_water00_01
    {0x767a6dfa43fa8e75ull, 512, 512},   // mgm02_wave00_nml
    {0xdf6e623545a5246aull, 512, 512},   // mgm02_wave_alb
    {0x749494b45fd0c04cull, 256, 256},   // mgm02_wave_msk
    {0xddcd1c1d2e096b40ull, 512, 512},   // mgm03_ocean00_nml, mgm04_ocean00_nml
    {0xa11da14e07bcbb66ull, 512, 512},   // mgm03_ocean01_nml
    {0x0ff64b7a2bdc869eull, 512, 512},   // mgm03_sea_face00_alb, mgm04_sea_face00_alb
    {0x778c0e7526bdd0abull, 512, 512},   // mgm03_sea_face00_mask, mgm04_sea_face00_mask
    {0xe1fc5f7d3ee78255ull, 512, 512},   // mgm03_sea_face00_rgh, mgm04_sea_face00_rgh
    {0x322bd4f26150d79cull, 512, 512},   // mgm03_sea_face01_alb
    {0x2dfdbc58b8e33f22ull, 512, 512},   // mgm03_sea_face_flw, mgm04_sea_face_flw
    {0x7ec2fa2ce9c4cc8aull, 256, 256},   // mgm03_sea_face_shadow_mask, mgm04_sea_face_shadow_mask
    {0x2f287d07d8a8ff3full, 512, 512},   // mgm03_sea_shine01_alb
    {0x189be14a801bb75aull, 512, 512},   // mgm03_sea_shine01_mask
    {0x7d817fc65a4f1b18ull, 512, 512},   // mgm03_wave00_nml
    {0x4f8c8e1b1f77c35full, 1024, 1024},   // mgm04_sea_face00_01_mask
    {0xf9809044af0b29d1ull, 512, 512},   // mgm05_game_ocean00_alb
    {0x0479fe349297395bull, 512, 512},   // mgm05_lose_ocean00_alb
    {0xf1557a17dcb34a47ull, 1024, 1024},   // mgm05_ocean01_nml
    {0x1559119a1c34f660ull, 512, 512},   // mgm05_wave01_nml
    {0x292f65b59544518aull, 512, 512},   // mgm06_water_bridge_alb
    {0x511268df1448a358ull, 256, 256},   // mgm06_water_bridge_hgt
    {0x9de121aae53a8fa7ull, 512, 512},   // mgm06_water_bridge_nml
    {0x7e1ffb96a00c68b2ull, 512, 512},   // mgm06_water_bridge_rgh
    {0x44514e0ce275a7deull, 512, 512},   // mgm06_water_flw
    {0xfcc8eef555505532ull, 256, 256},   // mgm06_water_hgt
    {0x3181b9a46bba1ddfull, 512, 512},   // mgm06_water_nml
    {0xdb810e30bc536887ull, 512, 512},   // mgmet_ocean00_tide
    {0xd552b793be1cb501ull, 1024, 1024},   // mgmet_ocean01_flw
    {0x18093a71b8908dfcull, 1024, 1024},   // mgmet_sea00_nml, sea00_nml
    {0xe98f41fbc78b49edull, 16, 1024},   // mgmet_wave00_msk
    {0x26f55ae9d3a0cff4ull, 1024, 1024},   // ocean00_flw
    {0x7e486f5a6dc68fb8ull, 1024, 1024},   // ocean01_flw
    {0x378e561cd76f5d29ull, 1024, 1024},   // pp00_ocean00_nml
    {0xe02ccc8107c47041ull, 128, 128},   // pp00_water02
    {0x49b37b79ed6355b2ull, 256, 256},   // pp00_water04, pp00_water_wriggle00_06
    {0xce46dc27879024d3ull, 256, 256},   // pp00_water06, pp00_waterfall00_splash00
    {0x4e60c81181d6dba8ull, 128, 128},   // pp00_water_bubble00
    {0xf690987f71144ad6ull, 512, 512},   // pp00_water_land00_00
    {0xcccc8db4d9188df6ull, 256, 256},   // pp00_water_land00_01
    {0x2651bdd6ddf1f98dull, 680, 679},   // pp00_water_land00_02
    {0x3c745f0f08395112ull, 256, 256},   // pp00_water_mask
    {0x0cf61a6556b4c8cbull, 256, 256},   // pp00_water_shave00
    {0x8e8ff73b5b50ee1bull, 256, 256},   // pp00_water_smoke00
    {0xc6bf8ce3df76cdb8ull, 256, 256},   // pp00_water_smoke01
    {0x19c785b8e15b325full, 128, 128},   // pp00_water_splash00
    {0xc4e7fb580e4c8902ull, 128, 128},   // pp00_waterfall00_flowmap00
    {0x78b062b90d8ffcc4ull, 128, 128},   // pp00_waterfall00_ring00
    {0x5e043c65fbe7473bull, 256, 256},   // pp00_waterfall00_splash_nml
    {0xad2f9b2f19b10c6eull, 2048, 2048},   // pp00_waterfall_alb
    {0xa2f98762ec34d89aull, 256, 256},   // pp00_waterfall_mtl
// end
};
static uint64_t water_hash(const void *p) {
    uint64_t h = 0xcbf29ce484222325ull, v;
    for (uint32_t i = 0; i < WATER_HASHED; i += 8) { memcpy(&v, (const uint8_t *)p + i, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; }
    return h;
}
// Cheap for the rest: the size has to match one in the list before anything is read
static int water_size(uint32_t w, uint32_t h) { for (size_t i = 0; i < sizeof k_water / sizeof *k_water; i++) if (k_water[i].w == w && k_water[i].h == h) return 1; return 0; }
static int water_tex(const void *mem, uint32_t w, uint32_t h) {
    uint64_t x = water_hash(mem);
    for (size_t i = 0; i < sizeof k_water / sizeof *k_water; i++) if (k_water[i].hash == x && k_water[i].w == w && k_water[i].h == h) return 1;
    return 0;
}
