/// @file device_types_table_test.cpp
/// @brief Tests for the node-type / subtype table (proto_device_types.h): lookups, names, platform
///        and behaviour flags, and the 10-bit type field end to end.

#include "device_yaml_snippet.h"
#include "proto_codecs.h"
#include "proto_device_model.h"
#include "proto_device_types.h"
#include "proto_heating_profiles.h"

#include <algorithm>
#include <set>
#include <span>
#include <string>
#include <utility>

#include "device_table_walk.h"
#include "test_helpers.h"

using namespace esphome::home_io_control;

// ============================================================================
// 10-bit node type survives the wire decode
// ============================================================================

TEST(DeviceTypesTable, RemoteControllerDecodesAsTypeNot255) {
  EXPECT_EQ(decode_packed_device_type(0xFF, 0xC0), DeviceType::REMOTE_CONTROLLER)
      << "packed bytes FF C0 are node type 1023, not the low byte 255";
  EXPECT_EQ(decode_packed_device_subtype(0xC0), 0u);
}

TEST(DeviceTypesTable, OnlyTheRemoteControllerTypeHandsOutItsKey) {
  EXPECT_TRUE(device_hands_out_key(DeviceType::REMOTE_CONTROLLER));
  EXPECT_FALSE(device_hands_out_key(DeviceType::ROLLER_SHUTTER));
  EXPECT_FALSE(device_hands_out_key(DeviceType::ELECTRICAL_HEATER));
  EXPECT_FALSE(device_hands_out_key(DeviceType::UNKNOWN)) << "a type with no row hands out nothing";
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    const bool flagged = (row.flags & device_type_flags::HANDS_OUT_KEY) != 0;
    EXPECT_EQ(flagged, row.type == DeviceType::REMOTE_CONTROLLER && row.subtype == 0)
        << format_device_ids(row.type, row.subtype) << ": the flag sits on the type row only";
    // A subtype answers like its type: the decision reads the type row, never the subtype's.
    EXPECT_EQ(device_hands_out_key(row.type), row.type == DeviceType::REMOTE_CONTROLLER)
        << format_device_ids(row.type, row.subtype);
  });
}

TEST(DeviceTypesTable, TestTypeDecodesAs1008) {
  EXPECT_EQ(decode_packed_device_type(0xFC, 0x00), DeviceType::TEST_AND_EVALUATION);
  EXPECT_EQ(decode_packed_device_type(0x3F, 0xC0), DeviceType::CENTRAL_HOUSE_CONTROL)
      << "255 is a type of its own (packed 3F C0), distinct from 1023";
}

TEST(DeviceTypesTable, PackedTypeAndSubtypeRoundTripAcrossTheTenBitRange) {
  for (const DeviceType type :
       {DeviceType::ROLLER_SHUTTER, DeviceType::ELECTRICAL_HEATER, DeviceType::CENTRAL_HOUSE_CONTROL,
        DeviceType::TEST_AND_EVALUATION, DeviceType::REMOTE_CONTROLLER}) {
    for (const uint8_t subtype : {0, 1, 2, 58}) {
      uint8_t msb = 0;
      uint8_t low = 0;
      encode_packed_device_type(type, subtype, msb, low);
      EXPECT_EQ(decode_packed_device_type(msb, low), type) << static_cast<unsigned>(type) << "/" << +subtype;
      EXPECT_EQ(decode_packed_device_subtype(low), subtype);
    }
  }
}

TEST(DeviceTypesTable, EncodeDropsBitsAboveTheWireField) {
  uint8_t msb = 0;
  uint8_t low = 0;
  encode_packed_device_type(static_cast<DeviceType>(0x402), 5, msb, low);  // bit 10 is outside the field
  EXPECT_EQ(decode_packed_device_type(msb, low), DeviceType::ROLLER_SHUTTER) << "must not alias into the subtype bits";
  EXPECT_EQ(decode_packed_device_subtype(low), 5u);
}

TEST(DeviceTypesTable, TypedBroadcastAddressCarriesTheFullTypeAndRoundTrips) {
  uint8_t addr[NODE_ID_SIZE]{};
  encode_broadcast_address(DeviceType::REMOTE_CONTROLLER, addr);
  EXPECT_EQ(addr[0], 0x00);
  EXPECT_EQ(addr[1], 0xFF);
  EXPECT_EQ(addr[2], 0xFF) << "low type bits 11 plus the all-subtypes mask 3F";
  EXPECT_EQ(broadcast_target_type(addr), DeviceType::REMOTE_CONTROLLER);

  encode_broadcast_address(DeviceType::ELECTRICAL_HEATER, addr);
  EXPECT_EQ(broadcast_target_type(addr), DeviceType::ELECTRICAL_HEATER);
}

// ============================================================================
// Lookups
// ============================================================================

TEST(DeviceTypesTable, ExactRowWinsAndAnUnnamedSubtypeFallsBackToTheTypeRow) {
  const DeviceTypeInfo *exact = find_device_type_info(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE);
  ASSERT_NE(exact, nullptr);
  EXPECT_EQ(exact->subtype, 1u);

  const DeviceTypeInfo *fallback = find_device_type_info(DeviceType::ELECTRICAL_HEATER, 9, DeviceModel::NONE);
  ASSERT_NE(fallback, nullptr);
  EXPECT_EQ(fallback->subtype, 0u) << "subtype 9 has no row of its own";

  EXPECT_EQ(find_exact_device_type_info(DeviceType::ELECTRICAL_HEATER, 9), nullptr);
  EXPECT_EQ(find_device_type_info(static_cast<DeviceType>(26), 0, DeviceModel::NONE), nullptr) << "26 is undefined";
}

TEST(DeviceTypesTable, EveryRowIsReachableAndTypeRowsComeFirst) {
  // A subtype row for a type with no type row of its own would be unreachable by name.
  for (const DeviceType type : {DeviceType::ROLLER_SHUTTER, DeviceType::LIGHT, DeviceType::LOCK, DeviceType::HEAT_PUMP,
                                DeviceType::REMOTE_CONTROLLER}) {
    EXPECT_NE(find_exact_device_type_info(type, 0), nullptr) << static_cast<unsigned>(type);
  }
}

TEST(DeviceTypesTable, YamlSelectableMatchesTheSchemaNames) {
  EXPECT_STREQ(yaml_device_type_name(DeviceType::ELECTRICAL_HEATER), "electrical_heater");
  EXPECT_STREQ(yaml_device_type_name(DeviceType::VERTICAL_EXTERIOR_AWNING), "vertical_exterior_awning");
  EXPECT_STREQ(yaml_device_type_name(DeviceType::DUAL_ROLLER_SHUTTER), "dual_roller_shutter");
  EXPECT_EQ(yaml_device_type_name(DeviceType::SECURE_CONFIGURATION_DEVICE), nullptr);
  EXPECT_EQ(yaml_device_type_name(DeviceType::REMOTE_CONTROLLER), nullptr);
  EXPECT_EQ(yaml_device_type_name(DeviceType::VENTILATION_POINT), nullptr);
}

// ============================================================================
// Names
// ============================================================================

TEST(DeviceTypesTable, KindNamesFollowTypeCommaSubtype) {
  EXPECT_EQ(format_device_kind(DeviceType::ELECTRICAL_HEATER, 1), "electrical heater, with adjustable setpoint");
  EXPECT_EQ(format_device_kind(DeviceType::ELECTRICAL_HEATER, 0), "electrical heater");
  EXPECT_EQ(format_device_kind(DeviceType::ROLLER_SHUTTER, 2), "roller shutter, with projection");
  EXPECT_EQ(format_device_kind(DeviceType::GARAGE_OPENER, 58), "garage opener, open/close only");
  EXPECT_EQ(format_device_kind(DeviceType::ROLLER_SHUTTER, 33), "roller shutter, subtype 33")
      << "a subtype without a name prints its number";
  EXPECT_EQ(format_device_kind(DeviceType::LOCK, 1), "window lock") << "a standalone name is not appended";
  EXPECT_EQ(format_device_kind(DeviceType::HEAT_PUMP, 2), "boiler (Atlantic)");
  EXPECT_EQ(format_device_kind(DeviceType::REMOTE_CONTROLLER, 0), "remote controller");
  EXPECT_EQ(format_device_kind(static_cast<DeviceType>(26), 0), "unknown type 0x1A");
  EXPECT_EQ(format_device_kind(static_cast<DeviceType>(26), 3), "unknown type 0x1A, subtype 3");
}

TEST(DeviceTypesTable, WireIdsPrintTypeAndSubtype) {
  EXPECT_EQ(format_device_ids(DeviceType::ELECTRICAL_HEATER, 1), "0x34/1");
  EXPECT_EQ(format_device_ids(DeviceType::REMOTE_CONTROLLER, 0), "0x3FF/0");
}

TEST(DeviceTypesTable, DiagnosticAndYamlFormsPrintTheFullTypeValue) {
  EXPECT_EQ(format_device_type_diagnostic(DeviceType::REMOTE_CONTROLLER), "remote_controller (0x3FF)");
  EXPECT_EQ(format_device_type_for_yaml(DeviceType::REMOTE_CONTROLLER), "0x3FF");
  EXPECT_EQ(format_device_type_for_yaml(DeviceType::ELECTRICAL_HEATER), "\"electrical_heater\"");
}

// ============================================================================
// Platform, capability and behaviour flags
// ============================================================================

TEST(DeviceTypesTable, PlatformNameFollowsTheRowNotTheType) {
  EXPECT_STREQ(device_platform_name(DeviceType::ELECTRICAL_HEATER, 1), "climate");
  EXPECT_STREQ(device_platform_name(DeviceType::ELECTRICAL_HEATER, 0), "climate");
  EXPECT_STREQ(device_platform_name(DeviceType::HEAT_PUMP, 0), "climate");
  EXPECT_STREQ(device_platform_name(DeviceType::HEATING_TEMPERATURE_INTERFACE, 0), "climate");
  EXPECT_EQ(device_platform_name(DeviceType::HEAT_PUMP, 1), nullptr);
  EXPECT_STREQ(device_platform_name(DeviceType::EXTERIOR_HEATING, 0), "fan");
  EXPECT_STREQ(device_platform_name(DeviceType::EXTERIOR_HEATING, 58), "fan");
  EXPECT_STREQ(device_platform_name(DeviceType::ROLLER_SHUTTER, 1), "cover");
  EXPECT_STREQ(device_platform_name(DeviceType::LIGHT, 58), "light");
  EXPECT_STREQ(device_platform_name(DeviceType::ON_OFF_SWITCH, 2), "switch");
  EXPECT_STREQ(device_platform_name(DeviceType::LOCK, 1), "lock");
  EXPECT_EQ(device_platform_name(DeviceType::LOCK, 2), nullptr) << "car controller has no platform";
  for (const DeviceType type : {DeviceType::VENTILATION_POINT, DeviceType::INTRUSION_ALARM,
                                DeviceType::SECURE_CONFIGURATION_DEVICE, DeviceType::REMOTE_CONTROLLER}) {
    EXPECT_FALSE(device_has_platform(type, 0)) << static_cast<unsigned>(type);
  }
  EXPECT_FALSE(device_has_platform(DeviceType::HEAT_PUMP, 1)) << "Atlantic profile: other register family";
  EXPECT_FALSE(device_has_platform(DeviceType::HEAT_PUMP, 2));
}

TEST(DeviceTypesTable, CapabilityClassIsSubtypeAware) {
  EXPECT_EQ(device_capability_class(DeviceType::ELECTRICAL_HEATER, 1), DeviceCapabilityClass::CLIMATE);
  EXPECT_EQ(device_capability_class(DeviceType::HEAT_PUMP, 0), DeviceCapabilityClass::CLIMATE);
  EXPECT_EQ(device_capability_class(DeviceType::HEAT_PUMP, 1), DeviceCapabilityClass::UNKNOWN)
      << "the Atlantic profiles must not be driven by the heating payloads";
  EXPECT_EQ(device_capability_class(DeviceType::HEAT_PUMP, 2), DeviceCapabilityClass::UNKNOWN);
  EXPECT_EQ(device_capability_class(DeviceType::SLIDING_WINDOW, 0), DeviceCapabilityClass::COVER);
  EXPECT_EQ(device_capability_class(static_cast<DeviceType>(26), 0), DeviceCapabilityClass::UNKNOWN);
}

TEST(DeviceTypesTable, MainParameterOnlyForSubtype58OfAnyTypeAndEveryGarageOpener) {
  const auto main_parameter_only = [](DeviceType type, uint8_t subtype) {
    return has_feature(device_features(type, subtype, DeviceModel::NONE), device_feature::MAIN_PARAMETER_ONLY);
  };
  EXPECT_TRUE(main_parameter_only(DeviceType::GARAGE_OPENER, 58));
  EXPECT_TRUE(main_parameter_only(DeviceType::GATE_OPENER, 58));
  EXPECT_TRUE(main_parameter_only(DeviceType::EXTERIOR_HEATING, 58));
  EXPECT_TRUE(main_parameter_only(DeviceType::EXTERIOR_HEATING, 0)) << "every exterior heater";
  EXPECT_TRUE(main_parameter_only(DeviceType::SWINGING_SHUTTER, 58));
  EXPECT_TRUE(main_parameter_only(DeviceType::ROLLER_SHUTTER, 58))
      << "subtype 58 is defined on every type, with or without a row of its own";
  EXPECT_TRUE(main_parameter_only(DeviceType::GARAGE_OPENER, 0)) << "the issue #163 behaviour stays";
  EXPECT_FALSE(main_parameter_only(DeviceType::ROLLER_SHUTTER, 0));
  EXPECT_FALSE(main_parameter_only(DeviceType::GATE_OPENER, 0));
  EXPECT_FALSE(main_parameter_only(DeviceType::SWINGING_SHUTTER, 1));
}

TEST(DeviceTypesTable, DimmableLightRowsAreTheRgbAndTunableWhiteSubtypes) {
  const auto has_levels = [](DeviceType type, uint8_t subtype) {
    return has_feature(device_features(type, subtype, DeviceModel::NONE), device_feature::LEVELS);
  };
  EXPECT_TRUE(has_levels(DeviceType::LIGHT, 1));
  EXPECT_TRUE(has_levels(DeviceType::LIGHT, 2));
  EXPECT_FALSE(has_levels(DeviceType::LIGHT, 0)) << "the plain light row leaves levels to `dimmable:`";
  EXPECT_FALSE(has_levels(DeviceType::LIGHT, 58));
}

// ============================================================================
// Paste-ready YAML
// ============================================================================

TEST(DeviceTypesTable, HeaterWithSetpointGetsAClimateSnippet) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::ELECTRICAL_HEATER, 1, "AABBCC",
                                                        /*metadata_complete=*/true, /*low_power=*/false);
  EXPECT_NE(snippet.find("  climate:\n"), std::string::npos) << snippet;
  EXPECT_NE(snippet.find("io_device_type: \"electrical_heater\""), std::string::npos) << snippet;
  EXPECT_NE(snippet.find("io_subtype: 1"), std::string::npos) << snippet;
  EXPECT_EQ(snippet.find("invert_position"), std::string::npos);
}

TEST(DeviceTypesTable, SnippetCarriesTheDeviceKeyOnlyWhenOneIsGiven) {
  const std::string key = "00112233445566778899AABBCCDDEEFF";
  const std::string keyed = build_device_yaml_snippet(DeviceType::ELECTRICAL_HEATER, 1, "AABBCC", true, false, key);
  EXPECT_NE(keyed.find("    system_key: \"" + key + "\"\n"), std::string::npos) << keyed;
  EXPECT_NE(keyed.find("io_subtype: 1"), std::string::npos);

  const std::string plain = build_device_yaml_snippet(DeviceType::ELECTRICAL_HEATER, 1, "AABBCC", true, false);
  EXPECT_EQ(plain.find("system_key"), std::string::npos);

  const std::string no_metadata = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "AABBCC", false, false, key);
  EXPECT_NE(no_metadata.find("system_key: \"" + key + "\""), std::string::npos)
      << "the key also rides in the shape used when the device withheld its type";
}

TEST(DeviceTypesTable, PlainHeaterGetsAClimateSnippet) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::ELECTRICAL_HEATER, 0, "AABBCC", true, false);
  EXPECT_NE(snippet.find("  climate:\n"), std::string::npos) << snippet;
  EXPECT_NE(snippet.find("io_subtype: 0"), std::string::npos) << snippet;
}

TEST(DeviceTypesTable, ExteriorHeatingGetsAFanSnippetForBothSubtypes) {
  for (const uint8_t subtype : {0, 58}) {
    const std::string snippet = build_device_yaml_snippet(DeviceType::EXTERIOR_HEATING, subtype, "AABBCC", true, false);
    EXPECT_NE(snippet.find("  fan:\n"), std::string::npos) << snippet;
    EXPECT_NE(snippet.find("io_device_type: \"exterior_heating\""), std::string::npos) << snippet;
    EXPECT_NE(snippet.find("io_subtype: " + std::to_string(subtype)), std::string::npos) << snippet;
  }
}

TEST(DeviceTypesTable, HeatPumpAndRemoteControllerGetNoSnippet) {
  EXPECT_TRUE(build_device_yaml_snippet(DeviceType::HEAT_PUMP, 1, "AABBCC", true, false).empty());
  EXPECT_TRUE(build_device_yaml_snippet(DeviceType::REMOTE_CONTROLLER, 0, "AABBCC", true, false).empty());
}

TEST(DeviceTypesTable, BrightnessOnlyLightSnippetSetsDimmable) {
  const std::string rgb = build_device_yaml_snippet(DeviceType::LIGHT, 1, "AABBCC", true, false);
  EXPECT_NE(rgb.find("  light:\n"), std::string::npos) << rgb;
  EXPECT_NE(rgb.find("dimmable: true"), std::string::npos) << rgb;

  const std::string onoff = build_device_yaml_snippet(DeviceType::LIGHT, 58, "AABBCC", true, false);
  EXPECT_NE(onoff.find("  light:\n"), std::string::npos) << onoff;
  EXPECT_EQ(onoff.find("dimmable"), std::string::npos) << onoff;

  const std::string plain = build_device_yaml_snippet(DeviceType::LIGHT, 0, "AABBCC", true, false);
  EXPECT_EQ(plain.find("dimmable"), std::string::npos) << plain;
}

TEST(DeviceTypesTable, UnnamedSubtypeOfACoverStillGetsACoverSnippet) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::ROLLER_SHUTTER, 33, "AABBCC", true, false);
  EXPECT_NE(snippet.find("  cover:\n"), std::string::npos) << snippet;
  EXPECT_NE(snippet.find("io_subtype: 33"), std::string::npos) << snippet;
}

// ============================================================================
// Capability-bit invariants
// ============================================================================

TEST(DeviceTypesTableFeatures, TiltImpliesLevels) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (has_feature(row.features, device_feature::TILT)) {
      EXPECT_TRUE(has_feature(row.features, device_feature::LEVELS)) << format_device_ids(row.type, row.subtype);
    }
  });
}

TEST(DeviceTypesTableFeatures, MainParameterOnlyHasNeitherTiltNorTheExtendedPositionFrame) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (!has_feature(row.features, device_feature::MAIN_PARAMETER_ONLY))
      return;
    EXPECT_FALSE(has_feature(row.features, device_feature::TILT)) << format_device_ids(row.type, row.subtype);
    EXPECT_FALSE(has_feature(row.features, device_feature::EXTENDED_POSITION_FRAME))
        << format_device_ids(row.type, row.subtype);
  });
}

TEST(DeviceTypesTableFeatures, ASubtypeRowKeepsItsTypesCapabilityClassUnlessItHasNone) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.subtype == 0 || row.capability == DeviceCapabilityClass::UNKNOWN)
      return;
    EXPECT_EQ(row.capability, device_capability_class(row.type, 0)) << format_device_ids(row.type, row.subtype);
  });
}

TEST(DeviceTypesTableFeatures, EveryPredicateAgreesWithTheRowsOwnClass) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    const std::string where = format_device_ids(row.type, row.subtype);
    const DeviceCapabilityClass cls = row.capability;
    EXPECT_EQ(device_capability_class(row.type, row.subtype), cls) << where;

    const bool takes_position = cls == DeviceCapabilityClass::COVER || cls == DeviceCapabilityClass::LIGHT ||
                                cls == DeviceCapabilityClass::SWITCH || cls == DeviceCapabilityClass::LOCK ||
                                cls == DeviceCapabilityClass::HEATER_LEVEL;
    EXPECT_EQ(device_takes_execute_position(row.type, row.subtype), takes_position) << where;

    if (cls == DeviceCapabilityClass::COVER || cls == DeviceCapabilityClass::LIGHT ||
        cls == DeviceCapabilityClass::SWITCH || cls == DeviceCapabilityClass::LOCK) {
      EXPECT_FALSE(device_has_no_motion(row.type, row.subtype)) << where << ": it moves";
    } else if (cls == DeviceCapabilityClass::HEATER_LEVEL || cls == DeviceCapabilityClass::WATER_HEATER) {
      EXPECT_TRUE(device_has_no_motion(row.type, row.subtype)) << where << ": it never moves";
    } else if (cls == DeviceCapabilityClass::CLIMATE) {
      // A heater commanded with an EXECUTE never moves. A register heater is read by its own poll,
      // never with the 0x03 status request whose reply could start the settle loop, so the
      // predicate leaves it out.
      const HeatingProfile *profile = find_heating_profile(row.type, row.subtype, DeviceModel::NONE);
      const bool execute_heater = profile != nullptr && profile->path != HeatingControlPath::PRIVATE_REGISTERS;
      EXPECT_EQ(device_has_no_motion(row.type, row.subtype), execute_heater) << where;
    }

    const std::string name = device_capability_class_name(row.type, row.subtype);
    EXPECT_EQ(name == "unknown", cls == DeviceCapabilityClass::UNKNOWN) << where;
  });
}

TEST(DeviceTypesTableFeatures, AnExplicitSubtype58RowIsTheVariantOfItsTypeRow) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.subtype != SUBTYPE_MAIN_PARAMETER_ONLY)
      return;
    EXPECT_EQ(row.features, main_parameter_only_variant(device_features(row.type, 0, DeviceModel::NONE)))
        << format_device_ids(row.type, row.subtype);
  });
}

TEST(DeviceTypesTableFeatures, GarageOpenerRowsHaveNoFavourite) {
  // Issue #163: the garage opener refuses the favourite alias.
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.type == DeviceType::GARAGE_OPENER) {
      EXPECT_FALSE(has_feature(row.features, device_feature::FAVORITE)) << format_device_ids(row.type, row.subtype);
    }
  });
}

TEST(DeviceTypesTableFeatures, NamedPositionValuesAreUniqueAboveTheClosedPositionAndOwnOneCapabilityEach) {
  DeviceFeatures seen;
  for (const NamedPosition &named : NAMED_POSITIONS) {
    EXPECT_GT(named.main_parameter, MAIN_PARAMETER_CLOSED) << named.name;
    EXPECT_FALSE(seen.intersects(named.feature)) << named.name << ": the capability is in more than one entry";
    seen |= named.feature;
    for (const NamedPosition &other : NAMED_POSITIONS) {
      if (&other != &named) {
        EXPECT_NE(other.main_parameter, named.main_parameter) << named.name << " and " << other.name;
      }
    }
  }
}

TEST(DeviceTypesTable, TheSnippetSuggestsInvertedAndDimmableFromTheKindsFeatures) {
  EXPECT_NE(
      build_device_yaml_snippet(DeviceType::HORIZONTAL_AWNING, 0, "AABBCC", true, false).find("invert_position: true"),
      std::string::npos);
  EXPECT_NE(build_device_yaml_snippet(DeviceType::LIGHT, 1, "AABBCC", true, false).find("dimmable: true"),
            std::string::npos);
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::LIGHT, 0, "AABBCC", true, false).find("dimmable"), std::string::npos);
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::LIGHT, 58, "AABBCC", true, false).find("dimmable"),
            std::string::npos);
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::ROLLER_SHUTTER, 0, "AABBCC", true, false).find("invert_position"),
            std::string::npos);
}

TEST(DeviceTypesTableFeatures, TiltNamedPositionsAndInversionBelongToCoverRowsOnly) {
  const DeviceFeatures cover_only = device_feature::TILT | device_feature::FAVORITE | device_feature::VENT |
                                    device_feature::PARTIAL | device_feature::PEDESTRIAN | device_feature::INVERTED;
  test::for_each_table_row([cover_only](const DeviceTypeInfo &row) {
    if (row.features.intersects(cover_only)) {
      EXPECT_EQ(row.capability, DeviceCapabilityClass::COVER) << format_device_ids(row.type, row.subtype);
    }
  });
}

TEST(DeviceTypesTableFeatures, WindowCompanionsAreExactlyWhereARegisterHeaterPollReadsTheWindowAndTheDetectionSetting) {
  const auto contains = [](const HeaterPollList &list, DeviceRegister fn) {
    return std::find(list.begin(), list.end(), fn) != list.end();
  };
  test::for_each_table_row([&contains](const DeviceTypeInfo &row) {
    IoDevice dev;
    dev.type = row.type;
    dev.subtype = row.subtype;
    dev.features = row.features;
    const bool polled_window =
        find_heating_profile(dev) != nullptr &&
        contains(device_poll_reads(dev, ReadingPoll::EVERY_POLL), DeviceRegister::WINDOW_OPEN) &&
        contains(device_poll_reads(dev, ReadingPoll::EVERY_POLL_MAY_MISS), DeviceRegister::OPEN_WINDOW_DETECTION);
    EXPECT_EQ(has_feature(row.features, device_feature::WINDOW_COMPANIONS), polled_window)
        << format_device_ids(row.type, row.subtype);
  });
}

TEST(DeviceTypesTableFeatures, ReportsHeatingLevelIsExactlyOnTheRowsWhoseProfileReportsALevel) {
  // The capability gates the `heating_level:` key and the profile decides whether the heater's status read carries a
  // level; were they to differ, a key would be accepted that never shows a state, or a level be read that nothing
  // shows. A level comes from the status of a level-path heater that carries one (a plain heater, not a pilot-wire
  // interface) or from a programme whose period the status read reports (a towel dryer).
  const auto reports_level = [](const HeatingProfile *profile) {
    return profile != nullptr &&
           ((profile->path == HeatingControlPath::HEATING_LEVEL && profile->status_reports_level) ||
            (profile->programme_period != nullptr && profile->programme_period->reports_level));
  };
  size_t rows_with_level = 0;
  const auto check = [&](const DeviceTypeInfo &row, DeviceModel model) {
    const bool has = has_feature(row.features, device_feature::REPORTS_HEATING_LEVEL);
    EXPECT_EQ(has, reports_level(find_heating_profile(row.type, row.subtype, model)))
        << format_device_ids(row.type, row.subtype) << " model " << static_cast<unsigned>(model);
    rows_with_level += has ? 1 : 0;
  };
  test::for_each_table_row([&check](const DeviceTypeInfo &row) { check(row, DeviceModel::NONE); });
  test::for_each_model_row([&check](const DeviceTypeInfo &row) { check(row, row.model); });
  // The plain heater (52/0) and the towel dryer, and no other row.
  EXPECT_EQ(rows_with_level, 2u);
}

TEST(DeviceTypesTableFeatures, TheExtendedPositionFrameIsOnlyOnRowsThatSendAPositionAndAreNotMainParameterOnly) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (!device_has_platform(row.type, row.subtype))
      return;
    const DeviceCapabilityClass capability = row.capability;
    const bool sends_position =
        capability == DeviceCapabilityClass::COVER || capability == DeviceCapabilityClass::LIGHT ||
        capability == DeviceCapabilityClass::SWITCH || capability == DeviceCapabilityClass::LOCK ||
        capability == DeviceCapabilityClass::HEATER_LEVEL;
    // One direction only: a row may send the short form without being main-parameter-only (the interior
    // venetian blind and dual roller shutter, whose functional parameter 1 is not a speed).
    if (has_feature(row.features, device_feature::EXTENDED_POSITION_FRAME)) {
      EXPECT_TRUE(sends_position && !has_feature(row.features, device_feature::MAIN_PARAMETER_ONLY))
          << format_device_ids(row.type, row.subtype);
    }
  });
}

TEST(DeviceTypesTableFeatures, EveryRowWithCapabilitiesHasAYamlSelectableType) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.features.empty())
      return;
    const DeviceTypeInfo *type_row = find_exact_device_type_info(row.type, 0);
    ASSERT_NE(type_row, nullptr) << format_device_ids(row.type, row.subtype);
    EXPECT_NE(type_row->flags & device_type_flags::YAML_SELECTABLE, 0u)
        << format_device_ids(row.type, row.subtype) << ": the Python mirror can only name a YAML-selectable type";
  });
}

// ============================================================================
// The experimental marker
// ============================================================================

TEST(DeviceTypesTableExperimental, ExactlyTheRowsNoCaptureOrReportConfirmsAreFlagged) {
  // The \todo list on DEVICE_TYPE_TABLE. Rows 1, 10 and 13 are absent on purpose: their changed
  // behaviour is experimental, their identity is not.
  const std::set<std::pair<DeviceType, uint8_t>> expected = {
      {DeviceType::LIGHT, 1},
      {DeviceType::LIGHT, 2},
      {DeviceType::LOCK, 1},
      {DeviceType::LOCK, 2},
      {DeviceType::SWINGING_SHUTTER, SUBTYPE_MAIN_PARAMETER_ONLY},
      {DeviceType::SLIDING_WINDOW, 1},
      {DeviceType::REMOTE_CONTROLLER, 2},
      {DeviceType::REMOTE_CONTROLLER, 3},
      {DeviceType::REMOTE_CONTROLLER, 4},
      {DeviceType::REMOTE_CONTROLLER, 5},
  };
  std::set<std::pair<DeviceType, uint8_t>> flagged;
  test::for_each_table_row([&flagged](const DeviceTypeInfo &row) {
    if ((row.flags & device_type_flags::EXPERIMENTAL) != 0)
      flagged.emplace(row.type, row.subtype);
  });
  EXPECT_EQ(flagged, expected);
}

TEST(DeviceTypesTableExperimental, NoTypeRowIsFlagged) {
  // A type row (subtype 0) is a confirmed identity; only subtype rows carry the marker. Model rows
  // are rows of their own that the plain walk does not visit, so the water heater models
  // (explorer_v4, electric_water_heater) are checked by the second walk.
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.subtype == 0) {
      EXPECT_EQ(row.flags & device_type_flags::EXPERIMENTAL, 0) << row.name;
    }
  });
  test::for_each_model_row([](const DeviceTypeInfo &row) {
    if (row.subtype == 0) {
      EXPECT_EQ(row.flags & device_type_flags::EXPERIMENTAL, 0) << row.name;
    }
  });
  EXPECT_FALSE(device_is_experimental(DeviceType::DOMESTIC_HOT_WATER, 0)) << "confirmed by issues #198 and #247";
  EXPECT_FALSE(device_is_experimental(DeviceType::ON_OFF_SWITCH, 2)) << "the micromodule is reported by issue #57";
}

TEST(DeviceTypesTableExperimental, TheLookupFlagsOnlyAnExactRow) {
  EXPECT_TRUE(device_is_experimental(DeviceType::SWINGING_SHUTTER, SUBTYPE_MAIN_PARAMETER_ONLY));
  EXPECT_TRUE(device_is_experimental(DeviceType::LIGHT, 1));
  EXPECT_FALSE(device_is_experimental(DeviceType::GATE_OPENER, SUBTYPE_MAIN_PARAMETER_ONLY))
      << "7/58 is reported working by issue #244";
  EXPECT_FALSE(device_is_experimental(DeviceType::GARAGE_OPENER, SUBTYPE_MAIN_PARAMETER_ONLY))
      << "5/58 is confirmed by issue #163";
  EXPECT_FALSE(device_is_experimental(DeviceType::GATE_OPENER, 0));
  EXPECT_FALSE(device_is_experimental(DeviceType::SLIDING_WINDOW, 9)) << "a subtype with no row behaves like its type";
  EXPECT_FALSE(device_is_experimental(static_cast<DeviceType>(26), 0)) << "a type the table does not know";
  for (const DeviceType unflagged :
       {DeviceType::INTERIOR_VENETIAN_BLIND, DeviceType::VERTICAL_INTERIOR_BLIND, DeviceType::DUAL_ROLLER_SHUTTER}) {
    EXPECT_FALSE(device_is_experimental(unflagged, 0)) << "its behaviour is experimental, not its identity";
  }
}

// ============================================================================
// Model rows (a model below a (type, subtype), YAML io_model:)
// ============================================================================

TEST(DeviceTypesTableModels, TheTowelDryerIsAModelRowOfTheHeaterWithASetpoint) {
  const DeviceTypeInfo *towel =
      find_device_model_info(DeviceType::ELECTRICAL_HEATER, SUBTYPE_HEATER_WITH_SETPOINT, DeviceModel::TOWEL_DRYER);
  ASSERT_NE(towel, nullptr);
  EXPECT_STREQ(towel->name, "towel_dryer");
  EXPECT_EQ(towel->model, DeviceModel::TOWEL_DRYER);
  EXPECT_FALSE(has_feature(towel->features, device_feature::WINDOW_COMPANIONS)) << "no window function";
  EXPECT_EQ(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER), towel->features);
  EXPECT_TRUE(has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE),
                          device_feature::WINDOW_COMPANIONS))
      << "without a model, 52/1 is the radiator";

  EXPECT_EQ(find_device_type_info(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER), towel);
  EXPECT_EQ(find_exact_device_type_info(DeviceType::ELECTRICAL_HEATER, 1)->model, DeviceModel::NONE)
      << "the exact (type, subtype) lookup never returns a model row";
  EXPECT_EQ(find_device_model_info(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE), nullptr);
}

TEST(DeviceTypesTableModels, AModelTheKindDoesNotOfferFallsBackToTheKind) {
  EXPECT_EQ(find_device_model_info(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::TOWEL_DRYER), nullptr);
  EXPECT_EQ(find_device_type_info(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::TOWEL_DRYER),
            find_exact_device_type_info(DeviceType::ELECTRICAL_HEATER, 0));
  EXPECT_EQ(find_device_type_info(DeviceType::ELECTRICAL_HEATER, 9, DeviceModel::TOWEL_DRYER),
            find_exact_device_type_info(DeviceType::ELECTRICAL_HEATER, 0))
      << "an unnamed subtype falls back to the type row, model or not";
  EXPECT_EQ(device_features(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::TOWEL_DRYER),
            device_features(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
}

TEST(DeviceTypesTableModels, OnlyTheElectricalHeatersAndTheWaterHeaterOfferModels) {
  std::set<std::pair<DeviceType, uint8_t>> with_models;
  test::for_each_table_row([&with_models](const DeviceTypeInfo &row) {
    if (device_offers_models(row.type, row.subtype))
      with_models.emplace(row.type, row.subtype);
  });
  EXPECT_EQ(with_models, (std::set<std::pair<DeviceType, uint8_t>>{{DeviceType::DOMESTIC_HOT_WATER, 0},
                                                                   {DeviceType::ELECTRICAL_HEATER, 0},
                                                                   {DeviceType::ELECTRICAL_HEATER, 1}}));
}

TEST(DeviceTypesTableModels, AModelRowKeepsTheIdentityOfTheRowAboveIt) {
  size_t rows = 0;
  std::set<std::string> names;
  test::for_each_model_row([&rows, &names](const DeviceTypeInfo &model) {
    rows++;
    const DeviceTypeInfo *above = find_exact_device_type_info(model.type, model.subtype);
    ASSERT_NE(above, nullptr) << model.name << ": a model row needs its (type, subtype) row";
    EXPECT_EQ(model.capability, above->capability) << model.name;
    EXPECT_EQ(model.flags, above->flags) << model.name << ": platform, naming and experimental flags are the row's";
    EXPECT_NE(model.model, DeviceModel::NONE);
    EXPECT_TRUE(names.insert(model.name).second) << model.name << " names two models";
    // A YAML identifier: lower-case letters and underscores, and digits after the first letter (explorer_v4).
    EXPECT_TRUE(model.name[0] >= 'a' && model.name[0] <= 'z') << model.name << ": a model name starts with a letter";
    for (const char *c = model.name; *c != '\0'; c++)
      EXPECT_TRUE((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_')
          << model.name << ": a model name is a YAML identifier";
    // The window companions and the night light follow the registers the model's poll reads, as for a subtype row.
    IoDevice dev;
    dev.type = model.type;
    dev.subtype = model.subtype;
    dev.model = model.model;
    dev.features = model.features;
    const auto polls = [&](DeviceRegister fn) {
      if (find_heating_profile(dev) == nullptr)
        return false;
      for (const ReadingPoll policy : {ReadingPoll::EVERY_POLL, ReadingPoll::EVERY_POLL_MAY_MISS}) {
        const HeaterPollList list = device_poll_reads(dev, policy);
        if (std::find(list.begin(), list.end(), fn) != list.end())
          return true;
      }
      return false;
    };
    EXPECT_EQ(has_feature(model.features, device_feature::WINDOW_COMPANIONS), polls(DeviceRegister::WINDOW_OPEN))
        << model.name;
    EXPECT_EQ(has_feature(model.features, device_feature::NIGHT_LIGHT), polls(DeviceRegister::NIGHT_LIGHT))
        << model.name;
  });
  EXPECT_EQ(rows, 5u);
}

TEST(DeviceTypesTable, OnlyTheTowelDryerRowHasTheCentralHeatingModeBit) {
  test::for_each_model_row([](const DeviceTypeInfo &model) {
    EXPECT_EQ(has_feature(model.features, device_feature::CENTRAL_HEATING_MODE),
              model.model == DeviceModel::TOWEL_DRYER)
        << model.name;
  });
  EXPECT_FALSE(has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE),
                           device_feature::CENTRAL_HEATING_MODE))
      << "a radiator has no central-heating mode";
}

TEST(DeviceTypesTable, OccupancyIsOnTheRadiatorAndTheHeaterWithLightOnly) {
  const auto occupancy = [](DeviceType type, uint8_t subtype, DeviceModel model) {
    return has_feature(device_features(type, subtype, model), device_feature::OCCUPANCY);
  };
  EXPECT_TRUE(occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)) << "radiator";
  EXPECT_TRUE(occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT));
  EXPECT_FALSE(occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER)) << "no known function";
  EXPECT_FALSE(occupancy(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::NONE)) << "no registers";
  EXPECT_FALSE(occupancy(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE));
  EXPECT_FALSE(occupancy(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
}

TEST(DeviceTypesTable, TheDryersPresenceSensorIsOnTheTowelDryerOnlyAndItsOccupancyDetectionIsNot) {
  const auto room_occupancy = [](DeviceType type, uint8_t subtype, DeviceModel model) {
    return has_feature(device_features(type, subtype, model), device_feature::ROOM_OCCUPANCY);
  };
  EXPECT_TRUE(room_occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER));
  EXPECT_FALSE(room_occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)) << "a radiator has 0x0110";
  EXPECT_FALSE(room_occupancy(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT));
  EXPECT_FALSE(room_occupancy(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE));
  EXPECT_FALSE(room_occupancy(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
  // Each of the two presence capabilities is on its own kinds: no kind has both, so the one YAML key shows one reading.
  test::for_each_model_row([](const DeviceTypeInfo &model) {
    EXPECT_FALSE(has_feature(model.features, device_feature::ROOM_OCCUPANCY) &&
                 has_feature(model.features, device_feature::OCCUPANCY))
        << model.name;
  });
}

TEST(DeviceTypesTable, TheRoomSensorsAreOnTheTowelDryerOnly) {
  const auto room_sensors = [](DeviceType type, uint8_t subtype, DeviceModel model) {
    return has_feature(device_features(type, subtype, model), device_feature::ROOM_SENSORS);
  };
  EXPECT_TRUE(room_sensors(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER));
  EXPECT_FALSE(room_sensors(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)) << "a radiator";
  EXPECT_FALSE(room_sensors(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT));
  EXPECT_FALSE(room_sensors(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE));
  EXPECT_FALSE(room_sensors(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE));
  EXPECT_FALSE(room_sensors(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
}

TEST(DeviceTypesTable, TheEnergyMeterIsOnTheRadiatorTheTowelDryerAndTheHeaterWithLightOnly) {
  const auto energy_meter = [](DeviceType type, uint8_t subtype, DeviceModel model) {
    return has_feature(device_features(type, subtype, model), device_feature::ENERGY_METER);
  };
  EXPECT_TRUE(energy_meter(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)) << "radiator";
  EXPECT_TRUE(energy_meter(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER));
  EXPECT_TRUE(energy_meter(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT));
  EXPECT_FALSE(energy_meter(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::NONE)) << "no registers";
  EXPECT_FALSE(energy_meter(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE));
  EXPECT_FALSE(energy_meter(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE))
      << "its energy is the water heater's";
  EXPECT_FALSE(energy_meter(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
}

TEST(DeviceTypesTable, TheRunTimersAreOnTheTowelDryerOnly) {
  const auto run_timers = [](DeviceType type, uint8_t subtype, DeviceModel model) {
    return has_feature(device_features(type, subtype, model), device_feature::RUN_TIMERS);
  };
  EXPECT_TRUE(run_timers(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER));
  EXPECT_FALSE(run_timers(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)) << "a radiator has no boost or drying";
  EXPECT_FALSE(run_timers(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT));
  EXPECT_FALSE(run_timers(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE));
  EXPECT_FALSE(run_timers(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE));
}
