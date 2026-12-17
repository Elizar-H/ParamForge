
#pragma once
// Generated std-only oracle. Old Qt planner at 24afdad, library version 4.0.0.
// Re-run capture SHA-256 before removing the obsolete parting projection:
// BF7095F78B4437D1D7370E67817285EEDDD947551DC1F6ECEF515C3A0D7F9F76
// STEP was independently imported in a headless Qt capture, not by Compute.
// Contains only resolved typed inputs and SHA metadata, not the original STEP bytes.
#include "compute/profile_plan_input.h"
#include "compute/nc_post.h"
#include <array>
#include <string_view>

namespace pf::fixture
{
struct ExpectedProfileSetup
{
    std::string_view setupId, preWireSha256, ncSha256;
    std::size_t instructionCount, transitionCount, moveCount;
};
struct ExpectedProfileWire
{
    compute::Controller controller;
    std::string_view heading, revision;
    compute::NcDisplayTargets targets;
    std::array<ExpectedProfileSetup, 2> setups;
};
struct ProfileFixture
{
    std::string_view sourceName, sourceSha256;
    std::size_t sourceByteCount;
    compute::ProfilePlanInput input;
    std::array<ExpectedProfileWire, 2> expected;
};

inline ProfileFixture sleeve28()
{
    return {
        .sourceName = "\320\222\321\202\321\203\320\273\320\272\320\260 \321\201 \321\200\320\260\321\201\321\202\320\276\321\207\320\272\320\276\320\271 28 \320\274\320\274.step",
        .sourceSha256 = "62FCE92ED89C2B9EA7CF1C697ECB39D0A436D0FDB910C10A1BBCCE81BCA55FB4",
        .sourceByteCount = 16929,
    .input = {
        .model = {
            .geometry = {
            .outer = {
                {"od2", {0x1.9000000000000p+6, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.a000000000000p+6, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
                {"od1", {0x1.e000000000000p+6, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.8000000000000p+3, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
            },
            .inner = {
                {"id2", {0x1.7a66666666666p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.6000000000000p+6, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
                {"id1", {0x1.2c00000000000p+6, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.c000000000000p+4, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
            },
            .firstEndLeft = false,
            .derivedBoreId = "id2",
            },
            .tools = {
                {"outside", "\320\235\320\260\321\200\321\203\320\266\320\275\321\213\320\271 \320\277\321\200\320\276\321\205\320\276\320\264\320\275\320\276\320\271 \321\200\320\265\320\267\320\265\321\206", false, 1, 1, 0x0.0000000000000p+0, 0x0.0000000000000p+0, 0x1.999999999999ap-2, 0x0.0000000000000p+0, std::nullopt},
                {"boring", "\320\240\320\260\321\201\321\202\320\276\321\207\320\275\320\260\321\217 \320\276\320\277\321\200\320\260\320\262\320\272\320\260 \303\230" "32", true, 2, 1, 0x1.4000000000000p+5, 0x1.f400000000000p+6, 0x1.999999999999ap-2, 0x0.0000000000000p+0, std::nullopt},
                {"axial", "\320\241\320\262\320\265\321\200\320\273\320\276 \303\230" "45", false, 3, 1, 0x0.0000000000000p+0, 0x1.2c00000000000p+7, 0x1.999999999999ap-2, 0x0.0000000000000p+0, compute::ProfileDrillPoint{0x1.6800000000000p+5, 0x1.d800000000000p+6}},
            },
            .cuts = {
                {"front", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od1", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od2", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"id2", "010", "boring", true, 0x1.0000000000000p+0, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"back", "020", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"id1", "020", "boring", true, 0x1.0000000000000p+0, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
            },
            .drilling = {"axial", 0x1.eb851eb851eb8p-4, 340, 0x0.0000000000000p+0},
            .labels = {
                {"back", "\320\227\320\260\320\264\320\275\320\270\320\271 \321\202\320\276\321\200\320\265\321\206"},
                {"drill", "\320\236\321\201\320\265\320\262\320\276\320\265 \321\201\320\262\320\265\321\200\320\273\320\265\320\275\320\270\320\265"},
                {"front", "\320\237\320\265\321\200\320\265\320\264\320\275\320\270\320\271 \321\202\320\276\321\200\320\265\321\206"},
                {"id1", "\320\236\321\202\320\262\320\265\321\200\321\201\321\202\320\270\320\265 2"},
                {"id2", "\320\236\321\202\320\262\320\265\321\200\321\201\321\202\320\270\320\265 1"},
                {"od1", "\320\250\320\265\320\271\320\272\320\260 2"},
                {"od2", "\320\250\320\265\320\271\320\272\320\260 1"},
            },
        },
        .stock = {
            .stockLength = 0x1.3f0a3d70a3d71p+7,
            .cutLength = 0x1.d800000000000p+6,
            .clearOut = 0x1.0000000000000p+7,
            .clearIn = 0x1.4800000000000p+5,
            .boreEntryDiameter = 0x1.6800000000000p+5,
            .drillDepth = 0x1.070a3d70a3d71p+7,
            .targetBoreDiameter = 0x1.2c00000000000p+6,
            .targetFlangeDiameter = 0x1.9000000000000p+6,
            .targetLength = 0x1.d000000000000p+6,
            .cutoffWidth = 0x1.8000000000000p+1,
            .partingFrontZ = -0x1.d800000000000p+6,
            .partingBackZ = -0x1.e400000000000p+6,
            .jawsFrontZ = -0x1.0d0a3d70a3d71p+7,
            .rawStockLength = 0x1.430a3d70a3d71p+7,
            .stockOverhang = 0x1.110a3d70a3d71p+7,
            .gripLength = 0x1.9000000000000p+4,
            .chuckClearance = 0x1.b0a3d70a3d70ap+3,
            .secondClampStart = 0x0.0000000000000p+0,
            .secondClampEnd = 0x1.9000000000000p+4,
            .availableSecondGrip = 0x1.a000000000000p+6,
            .firstGripLand = 0,
            .lastGripLand = 0,
            .softJawPocketDiameter = 0x1.9000000000000p+6,
            .softJawPocketDepth = 0x1.9000000000000p+4,
            .targetBodyDiameter = 0x1.e000000000000p+6,
        },
        .split = {
        },
            .firstSetupId = "010",
            .secondSetupId = "020",
            .stockDiameter = 0x1.f000000000000p+6,
            .stockBore = 0x0.0000000000000p+0,
            .trimAllowance = 0x1.0000000000000p+1,
            .frontFacingAllowance = 0x1.0000000000000p+1,
            .clearanceX = 0x1.0000000000000p+1,
            .clearanceZ = 0x1.8000000000000p+1,
            .finishAllowance = 0x1.999999999999ap-3,
            .rpmMax = 0x1.2c00000000000p+10,
            .simulationBlank = false,
    },
    .expected = {{
        {compute::Controller::AxiomaControl, "PARAMFORGE 4.0.0 - V-A107EDAB42F6CB5D", "119EE15403F441D2", {0x1.070a3d70a3d71p+7, 0x1.9000000000000p+6, 0x1.2c00000000000p+6, 0x1.d000000000000p+6, 0x0.0000000000000p+0}, {{
            {"010", "BF37BE3D32CDEE6E29F7A853644FE523846C21967ACA4011339A33EB2C4B7209", "407B0BE9C506235EF0740C0A342D80818B7C05A9BE1510804416743909945CD3", 127, 9, 73},
            {"020", "87A69C204B67D5656734B1B3D33A09EE205A6927CF9A97FD488434C1299FBF12", "8660BEBD4F5F201710D2EFFA5E074BCB9E541F948491798FDD3FDFCD7252647C", 140, 4, 108},
        }}},
        {compute::Controller::Sinumerik840Dsl, "PARAMFORGE 4.0.0 - V-429A39B4C9117CF7", "B5AAF9DAAA2EFE69", {0x1.070a3d70a3d71p+7, 0x1.9000000000000p+6, 0x1.2c00000000000p+6, 0x1.d000000000000p+6, 0x0.0000000000000p+0}, {{
            {"010", "BF37BE3D32CDEE6E29F7A853644FE523846C21967ACA4011339A33EB2C4B7209", "3F223F42DBC84D63F2BB4A15CEF49DFA9BC16263296A03FC362650918C614852", 127, 9, 73},
            {"020", "87A69C204B67D5656734B1B3D33A09EE205A6927CF9A97FD488434C1299FBF12", "C0C9318B0A4E79C65C7F72ECFAC1B2613AF9CA5D56C1B2B69905D9079661207F", 140, 4, 108},
        }}},
    }},
    };
}

inline ProfileFixture shaft148Left()
{
    return {
        .sourceName = "\320\237\321\200\320\270\320\262\320\276\320\264\320\275\320\276\320\271 \320\262\320\260\320\273 148 \321\201 \321\207\320\265\321\202\321\213\321\200\321\214\320\274\321\217 \321\210\320\265\320\271\320\272\320\260\320\274\320\270.step",
        .sourceSha256 = "BD20A17C86F3CC3CC402EFFDDF0D6F2404BE22B9B7E2B66AACFF138F3EE97F0F",
        .sourceByteCount = 21994,
    .input = {
        .model = {
            .geometry = {
            .outer = {
                {"od4", {0x1.2000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.2000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.0000000000000p+0, 0x1.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
                {"od3", {0x1.d000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.8000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
                {"od2", {0x1.7000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.a000000000000p+4, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}},
                {"od1", {0x1.e000000000000p+4, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.3000000000000p+5, 0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x0.0000000000000p+0, 0x0.0000000000000p+0}, {0x1.0000000000000p+1, 0x1.0000000000000p+1}},
            },
            .inner = {
            },
            .firstEndLeft = true,
            .derivedBoreId = "",
            },
            .tools = {
                {"outside", "\320\235\320\260\321\200\321\203\320\266\320\275\321\213\320\271 \320\277\321\200\320\276\321\205\320\276\320\264\320\275\320\276\320\271 \321\200\320\265\320\267\320\265\321\206", false, 1, 1, 0x0.0000000000000p+0, 0x0.0000000000000p+0, 0x1.999999999999ap-2, 0x0.0000000000000p+0, std::nullopt},
            },
            .cuts = {
                {"front", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od3", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od4", "010", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"back", "020", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od2", "020", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
                {"od1", "020", "outside", true, 0x1.0000000000000p+1, 0x1.999999999999ap-3, 0x1.999999999999ap-4, 0x1.4000000000000p+6, "", 0},
            },
            .drilling = {"", 0x0.0000000000000p+0, 0, 0x0.0000000000000p+0},
            .labels = {
                {"back", "\320\227\320\260\320\264\320\275\320\270\320\271 \321\202\320\276\321\200\320\265\321\206"},
                {"drill", "\320\236\321\201\320\265\320\262\320\276\320\265 \321\201\320\262\320\265\321\200\320\273\320\265\320\275\320\270\320\265"},
                {"front", "\320\237\320\265\321\200\320\265\320\264\320\275\320\270\320\271 \321\202\320\276\321\200\320\265\321\206"},
                {"od1", "\320\250\320\265\320\271\320\272\320\260 4"},
                {"od2", "\320\250\320\265\320\271\320\272\320\260 3"},
                {"od3", "\320\250\320\265\320\271\320\272\320\260 2"},
                {"od4", "\320\250\320\265\320\271\320\272\320\260 1"},
            },
        },
        .stock = {
            .stockLength = 0x1.7800000000000p+7,
            .cutLength = 0x1.2c00000000000p+7,
            .clearOut = 0x1.0800000000000p+6,
            .clearIn = -0x1.0000000000000p+2,
            .boreEntryDiameter = 0x0.0000000000000p+0,
            .drillDepth = 0x0.0000000000000p+0,
            .targetBoreDiameter = 0x0.0000000000000p+0,
            .targetFlangeDiameter = 0x1.2000000000000p+5,
            .targetLength = 0x1.2800000000000p+7,
            .cutoffWidth = 0x1.8000000000000p+1,
            .partingFrontZ = -0x1.2c00000000000p+7,
            .partingBackZ = -0x1.3200000000000p+7,
            .jawsFrontZ = -0x1.4600000000000p+7,
            .rawStockLength = 0x1.7c00000000000p+7,
            .stockOverhang = 0x1.4a00000000000p+7,
            .gripLength = 0x1.9000000000000p+4,
            .chuckClearance = 0x1.4000000000000p+3,
            .secondClampStart = 0x1.0000000000000p+0,
            .secondClampEnd = 0x1.a000000000000p+4,
            .availableSecondGrip = 0x1.1800000000000p+5,
            .firstGripLand = 0,
            .lastGripLand = 0,
            .softJawPocketDiameter = 0x1.2000000000000p+5,
            .softJawPocketDepth = 0x1.a000000000000p+4,
            .targetBodyDiameter = 0x1.e000000000000p+4,
        },
        .split = {
        },
            .firstSetupId = "010",
            .secondSetupId = "020",
            .stockDiameter = 0x1.f000000000000p+5,
            .stockBore = 0x0.0000000000000p+0,
            .trimAllowance = 0x1.0000000000000p+1,
            .frontFacingAllowance = 0x1.0000000000000p+1,
            .clearanceX = 0x1.0000000000000p+1,
            .clearanceZ = 0x1.8000000000000p+1,
            .finishAllowance = 0x1.999999999999ap-3,
            .rpmMax = 0x1.2c00000000000p+10,
            .simulationBlank = false,
    },
    .expected = {{
        {compute::Controller::AxiomaControl, "PARAMFORGE 4.0.0 - V-9EB813A3AA787A4A", "B19164F6D2575F41", {0x0.0000000000000p+0, 0x1.2000000000000p+5, 0x0.0000000000000p+0, 0x1.2800000000000p+7, 0x0.0000000000000p+0}, {{
            {"010", "320C899FD058386E638ECC364C2F8E321BFBA62417FE7CA88F351D347E96C3E4", "3746ED71E9A30A83787D3C7209047F44AA1EBBBFB9BC3AB759442E47ECA595EE", 104, 8, 67},
            {"020", "39E9E7BE2C511EF0F5AA502C7C3CD9CC9D6A2C98C87C3FF6F88A06FD8A174B34", "21071D77CEA0E26195239A772113CF2E677776E846B910DF88A3103CE06764C2", 115, 8, 78},
        }}},
        {compute::Controller::Sinumerik840Dsl, "PARAMFORGE 4.0.0 - V-CFBD7383EBFED19A", "CB38513D46D0E37A", {0x0.0000000000000p+0, 0x1.2000000000000p+5, 0x0.0000000000000p+0, 0x1.2800000000000p+7, 0x0.0000000000000p+0}, {{
            {"010", "320C899FD058386E638ECC364C2F8E321BFBA62417FE7CA88F351D347E96C3E4", "75510AD17BE13D5F3B5F073E83284798BE298E4444CD24A599E1806D5C41871A", 104, 8, 67},
            {"020", "39E9E7BE2C511EF0F5AA502C7C3CD9CC9D6A2C98C87C3FF6F88A06FD8A174B34", "B38718332BACF95F362DC6A0AD6629B8F6E977543CFF82FDA238D97EE8D72176", 115, 8, 78},
        }}},
    }},
    };
}

} // namespace pf::fixture
