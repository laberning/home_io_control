/// @file device_kind_predicates_test.cpp
/// @brief What the node-type table answers for a kind: tilt support, the capability class and its name, the kinds
/// without motion, the operation profile name and the inversion default.

#include "device_types.h"
#include "device_features.h"
#include "device_model.h"

#include "test_helpers.h"

using namespace esphome::home_io_control;

// ========================================================================================
// Tilt support (device_feature::TILT of the node-type table row)
// the venetian blinds, vertical interior blinds, exterior venetian blinds and louvre blinds
// ========================================================================================

TEST(DeviceKindPredicates, DeviceSupportsTilt_VenetianBlind) {
  EXPECT_TRUE(
      has_feature(device_features(DeviceType::INTERIOR_VENETIAN_BLIND, 0, DeviceModel::NONE), device_feature::TILT))
      << "INTERIOR_VENETIAN_BLIND should support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsNoTilt_VerticalInteriorBlind) {
  // VELUX KLF 200 API specification, Appendix 2 lists no slat parameter for type 10.
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::VERTICAL_INTERIOR_BLIND, 0, DeviceModel::NONE), device_feature::TILT))
      << "VERTICAL_INTERIOR_BLIND has no slat angle";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_ExternalVenetianBlind) {
  EXPECT_TRUE(
      has_feature(device_features(DeviceType::EXTERIOR_VENETIAN_BLIND, 0, DeviceModel::NONE), device_feature::TILT))
      << "EXTERIOR_VENETIAN_BLIND should support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_LouvreBlind) {
  EXPECT_TRUE(has_feature(device_features(DeviceType::LOUVRE_BLIND, 0, DeviceModel::NONE), device_feature::TILT))
      << "LOUVRE_BLIND should support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_RollerShutterNotTilt) {
  EXPECT_FALSE(has_feature(device_features(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE), device_feature::TILT))
      << "ROLLER_SHUTTER must NOT support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_AwningNotTilt) {
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::VERTICAL_EXTERIOR_AWNING, 0, DeviceModel::NONE), device_feature::TILT))
      << "VERTICAL_EXTERIOR_AWNING must NOT support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_LightNotTilt) {
  EXPECT_FALSE(has_feature(device_features(DeviceType::LIGHT, 0, DeviceModel::NONE), device_feature::TILT))
      << "LIGHT must NOT support tilt";
}

TEST(DeviceKindPredicates, DeviceSupportsTilt_UnknownNotTilt) {
  EXPECT_FALSE(has_feature(device_features(DeviceType::UNKNOWN, 0, DeviceModel::NONE), device_feature::TILT))
      << "UNKNOWN must NOT support tilt";
}

// ========================================================================================
// Device capability class: additional types from the doxygen-enumerated DeviceType
// that are in proto_frame.h but not tested in device_profiles_test.cpp
// ========================================================================================

TEST(DeviceKindPredicates, DeviceCapabilityClass_WindowOpenerIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::WINDOW_OPENER, 0), DeviceCapabilityClass::COVER)
      << "WINDOW_OPENER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_GarageOpenerIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::GARAGE_OPENER, 0), DeviceCapabilityClass::COVER)
      << "GARAGE_OPENER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_GateOpenerIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::GATE_OPENER, 0), DeviceCapabilityClass::COVER)
      << "GATE_OPENER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_RollingDoorOpenerIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::ROLLING_DOOR_OPENER, 0), DeviceCapabilityClass::COVER)
      << "ROLLING_DOOR_OPENER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_DualShutterIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::DUAL_ROLLER_SHUTTER, 0), DeviceCapabilityClass::COVER)
      << "DUAL_ROLLER_SHUTTER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_VentilationPointIsSwitch) {
  EXPECT_EQ(device_capability_class(DeviceType::VENTILATION_POINT, 0), DeviceCapabilityClass::SWITCH)
      << "VENTILATION_POINT must be classified as SWITCH (binary on/off)";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_ExteriorHeatingIsAHeatLevelNotClimate) {
  EXPECT_EQ(device_capability_class(DeviceType::EXTERIOR_HEATING, 0), DeviceCapabilityClass::HEATER_LEVEL)
      << "EXTERIOR_HEATING takes a heat level in the position field, so the climate gate must not reach it";
  EXPECT_FALSE(device_supports_climate_control(DeviceType::EXTERIOR_HEATING, 0));
  EXPECT_TRUE((device_capability_class(DeviceType::EXTERIOR_HEATING, 0) == DeviceCapabilityClass::HEATER_LEVEL));
  EXPECT_TRUE(device_takes_execute_position(DeviceType::EXTERIOR_HEATING, 0));
  EXPECT_FALSE((device_capability_class(DeviceType::EXTERIOR_HEATING, 0) == DeviceCapabilityClass::COVER))
      << "not a cover";
  EXPECT_NE(device_capability_class(DeviceType::EXTERIOR_HEATING, 0), DeviceCapabilityClass::LIGHT);
}

TEST(DeviceKindPredicates, DevicesWithoutMotion) {
  EXPECT_TRUE(device_has_no_motion(DeviceType::EXTERIOR_HEATING, 0));
  EXPECT_TRUE(device_has_no_motion(DeviceType::EXTERIOR_HEATING, 58));
  EXPECT_TRUE(device_has_no_motion(DeviceType::ELECTRICAL_HEATER, 0)) << "heating levels";
  EXPECT_FALSE(device_has_no_motion(DeviceType::ELECTRICAL_HEATER, 1)) << "register heaters are not polled with 0x03";
  EXPECT_FALSE(device_has_no_motion(DeviceType::ROLLER_SHUTTER, 0));
  EXPECT_FALSE(device_has_no_motion(DeviceType::LIGHT, 0));
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_HeatPumpIsClimate) {
  EXPECT_EQ(device_capability_class(DeviceType::HEAT_PUMP, 0), DeviceCapabilityClass::CLIMATE)
      << "HEAT_PUMP must be classified as CLIMATE";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_VerticalDescending) {
  // ExternalVenetianBlind is explicitly in the COVER switch arm of device_capability_class
  EXPECT_EQ(device_capability_class(DeviceType::EXTERIOR_VENETIAN_BLIND, 0), DeviceCapabilityClass::COVER)
      << "EXTERIOR_VENETIAN_BLIND must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_CurtainTrackIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::CURTAIN_TRACK, 0), DeviceCapabilityClass::COVER)
      << "CURTAIN_TRACK must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_SwingingShutterIsCover) {
  EXPECT_EQ(device_capability_class(DeviceType::SWINGING_SHUTTER, 0), DeviceCapabilityClass::COVER)
      << "SWINGING_SHUTTER must be classified as COVER";
}

TEST(DeviceKindPredicates, DeviceCapabilityClass_PergolaIsPlainPositionCover) {
  // The louvres move on the main parameter (0x0000 open, 0xC800 closed).
  EXPECT_EQ(device_capability_class(DeviceType::BIOCLIMATIC_PERGOLA, 0), DeviceCapabilityClass::COVER)
      << "BIOCLIMATIC_PERGOLA must be classified as COVER";
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::BIOCLIMATIC_PERGOLA, 0, DeviceModel::NONE), device_feature::TILT))
      << "BIOCLIMATIC_PERGOLA louvres move on the main parameter";
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::BIOCLIMATIC_PERGOLA, 0, DeviceModel::NONE), device_feature::VENT));
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::BIOCLIMATIC_PERGOLA, 0, DeviceModel::NONE), device_feature::INVERTED))
      << "0x0000 is open, as for a vertical cover";
  EXPECT_STREQ(yaml_device_type_name(DeviceType::BIOCLIMATIC_PERGOLA), "bioclimatic_pergola");
  EXPECT_STREQ(device_operation_profile_name(DeviceType::BIOCLIMATIC_PERGOLA, 0), "cover_position");
}

// ========================================================================================
// Device operation profile name: LOCK, CLIMATE, SENSOR, BEACON not yet covered
// ========================================================================================

TEST(DeviceKindPredicates, DeviceOperationProfileName_Lock) {
  EXPECT_STREQ(device_operation_profile_name(DeviceType::LOCK, 0), "lock")
      << "LOCK device type should have 'lock' operation profile";
}

TEST(DeviceKindPredicates, DeviceOperationProfileName_Beacon) {
  EXPECT_STREQ(device_operation_profile_name(DeviceType::BEACON, 0), "beacon")
      << "BEACON device type should have 'beacon' operation profile";
}

TEST(DeviceKindPredicates, DeviceOperationProfileName_IntrusionAlarm) {
  EXPECT_STREQ(device_operation_profile_name(DeviceType::INTRUSION_ALARM, 0), "sensor")
      << "INTRUSION_ALARM device type should have 'sensor' operation profile";
}

TEST(DeviceKindPredicates, DeviceOperationProfileName_HeatingInterface) {
  EXPECT_STREQ(device_operation_profile_name(DeviceType::HEATING_TEMPERATURE_INTERFACE, 0), "climate")
      << "HEATING_TEMPERATURE_INTERFACE device type should have 'climate' operation profile";
}

// ========================================================================================
// Device capability class: classification of a kind and the name of its class
// ========================================================================================

TEST(DeviceKindPredicates, DeviceCapabilityClassClassification) {
  EXPECT_EQ(device_capability_class(DeviceType::UNKNOWN, 0), DeviceCapabilityClass::UNKNOWN)
      << "UNKNOWN should map to UNKNOWN";
  EXPECT_EQ(device_capability_class(DeviceType::VERTICAL_INTERIOR_BLIND, 0), DeviceCapabilityClass::COVER)
      << "blind should be COVER";
  EXPECT_EQ(device_capability_class(DeviceType::INTERIOR_VENETIAN_BLIND, 0), DeviceCapabilityClass::COVER)
      << "venetian blind should be COVER";
  EXPECT_EQ(device_capability_class(DeviceType::ROLLER_SHUTTER, 0), DeviceCapabilityClass::COVER)
      << "roller shutter should be COVER";
  EXPECT_EQ(device_capability_class(DeviceType::SECURE_CONFIGURATION_DEVICE, 0), DeviceCapabilityClass::UNKNOWN)
      << "a secure configuration device is no entity class";
  EXPECT_EQ(device_capability_class(DeviceType::VERTICAL_EXTERIOR_AWNING, 0), DeviceCapabilityClass::COVER)
      << "awning should be COVER";
  EXPECT_EQ(device_capability_class(DeviceType::LIGHT, 0), DeviceCapabilityClass::LIGHT) << "light should be LIGHT";
  EXPECT_EQ(device_capability_class(DeviceType::ON_OFF_SWITCH, 0), DeviceCapabilityClass::SWITCH)
      << "on/off switch should be SWITCH";
  EXPECT_EQ(device_capability_class(DeviceType::LOCK, 0), DeviceCapabilityClass::LOCK) << "lock should be LOCK";
  EXPECT_EQ(device_capability_class(DeviceType::HEATING_TEMPERATURE_INTERFACE, 0), DeviceCapabilityClass::CLIMATE)
      << "heating temperature interface should be CLIMATE";
  EXPECT_EQ(device_capability_class(DeviceType::BEACON, 0), DeviceCapabilityClass::BEACON) << "beacon should be BEACON";
  EXPECT_EQ(device_capability_class(DeviceType::INTRUSION_ALARM, 0), DeviceCapabilityClass::SENSOR)
      << "intrusion alarm should be SENSOR";
}

TEST(DeviceKindPredicates, DeviceCapabilityClassName) {
  EXPECT_STREQ(device_capability_class_name(DeviceType::ROLLER_SHUTTER, 0), "cover")
      << "roller shutter class name should be 'cover'";
  EXPECT_STREQ(device_capability_class_name(DeviceType::LIGHT, 0), "light") << "light class name should be 'light'";
  EXPECT_STREQ(device_capability_class_name(DeviceType::ON_OFF_SWITCH, 0), "switch")
      << "switch class name should be 'switch'";
  EXPECT_STREQ(device_capability_class_name(DeviceType::UNKNOWN, 0), "unknown")
      << "unknown class name should be 'unknown'";
}
