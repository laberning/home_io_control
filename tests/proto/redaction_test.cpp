/// @file redaction_test.cpp
/// @brief Tests for the key-material redaction guarantee (redaction.h, log_frame.h).

#include "log_frame.h"
#include "proto_commands.h"
#include "proto_crypto.h"
#include "proto_frame.h"
#include "redaction.h"

#include "key_text_check.h"
#include "test_helpers.h"

#include <cstring>
#include <string>

using namespace esphome::home_io_control;
using test::text_contains_key_hex;

// ============================================================================
// contains_key_material()
// ============================================================================

TEST(Redaction, ContainsKeyMaterial_DetectsExactKey) {
  uint8_t buf[32] = {0};
  memcpy(buf + 5, test::TEST_SYSTEM_KEY, sizeof(test::TEST_SYSTEM_KEY));
  EXPECT_TRUE(contains_key_material(buf, sizeof(buf), test::TEST_SYSTEM_KEY));
}

TEST(Redaction, ContainsKeyMaterial_AbsentForUnrelatedBuffer) {
  uint8_t buf[32];
  for (size_t i = 0; i < sizeof(buf); i++)
    buf[i] = static_cast<uint8_t>(i);
  EXPECT_FALSE(contains_key_material(buf, sizeof(buf), test::TEST_SYSTEM_KEY));
}

TEST(Redaction, ContainsKeyMaterial_ShortBufferNeverMatches) {
  uint8_t buf[8] = {0};
  EXPECT_FALSE(contains_key_material(buf, sizeof(buf), test::TEST_SYSTEM_KEY));
}

// ============================================================================
// contains_key_material() — also covers 1W-recovered keys (crypt_1w_key())
// ============================================================================
// The 1W key-wrap primitive (crypt_1w_key(), Phase 3A Step 1) recovers a plaintext network key
// from an overheard CMD_ONEWAY_ADD_CONTROLLER (0x30) frame. That recovered key is exactly the
// kind of "real key material" contains_key_material() exists to catch — verify the generic
// scanner works on a 1W key with zero 1W-specific code, so a later step that reports/logs the
// recovered key can lean on the existing guarantee rather than inventing a new one.

TEST(Redaction, ContainsKeyMaterial_DetectsRecovered1wKey) {
  const uint8_t node[NODE_ID_SIZE] = {0xAB, 0xCD, 0xEF};
  // Published add-controller vector (CC0-1.0;
  // tests/corpus/captures/enrollment/reference_1w_enrollment_add_controller_kat.yaml).
  const uint8_t wire_ciphertext[AES_KEY_SIZE] = {0x7E, 0x60, 0x49, 0x1F, 0x97, 0x6A, 0xDF, 0x65,
                                                 0x3D, 0xB0, 0xED, 0x78, 0x5E, 0x49, 0xA2, 0x01};

  uint8_t recovered_key[AES_KEY_SIZE] = {0};
  ASSERT_TRUE(crypto::crypt_1w_key(node, wire_ciphertext, recovered_key));

  uint8_t buf[32] = {0};
  memcpy(buf + 3, recovered_key, sizeof(recovered_key));
  EXPECT_TRUE(contains_key_material(buf, sizeof(buf), recovered_key))
      << "the generic key-material scanner must catch a 1W-recovered key exactly as it catches a "
         "2W system key";

  // The ciphertext that actually rides on the wire is not the recovered key — logging the raw
  // 0x30 payload bytes (as any un-redacted frame log already does today) does not by itself leak
  // the plaintext network key, unlike the 2W CMD_KEY_TRANSFER payload.
  EXPECT_FALSE(contains_key_material(wire_ciphertext, sizeof(wire_ciphertext), recovered_key))
      << "the wire ciphertext must not equal the recovered plaintext key";
}

// ============================================================================
// command_carries_key_material()
// ============================================================================

TEST(Redaction, CommandCarriesKeyMaterial_KeyTransferAndChallengePair) {
  EXPECT_TRUE(command_carries_key_material(CMD_KEY_TRANSFER));
  EXPECT_TRUE(command_carries_key_material(CMD_CHALLENGE_REQ));
  EXPECT_TRUE(command_carries_key_material(CMD_CHALLENGE_RESP));
  // The 1W add-controller payload unwraps to the network key using only public inputs (the
  // TRANSFER_KEY and the sender address in the same frame header), so rendering it verbatim is
  // equivalent to printing the key.
  EXPECT_TRUE(command_carries_key_material(CMD_ONEWAY_ADD_CONTROLLER));
  EXPECT_FALSE(command_carries_key_material(CMD_KEY_INIT));
  EXPECT_FALSE(command_carries_key_material(CMD_KEY_CONFIRM));
  EXPECT_FALSE(command_carries_key_material(CMD_ONEWAY_REMOVE));
}

// ============================================================================
// render_frame_hex_redacted()
// ============================================================================

TEST(Redaction, RenderFrameHexRedacted_MasksKeyTransferPayload) {
  IoFrame key_init{};
  ASSERT_TRUE(create_key_init(key_init, test::OWN_ID, test::DST_ID));
  const uint8_t challenge[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};

  IoFrame kt{};
  ASSERT_TRUE(create_key_transfer(kt, key_init, test::DST_ID, test::OWN_ID, test::TEST_SYSTEM_KEY, challenge));

  uint8_t wire[FRAME_MAX_SIZE] = {0};
  uint8_t len = serialize(kt, wire, sizeof(wire));
  ASSERT_EQ(len, FRAME_MIN_SIZE + AES_KEY_SIZE) << "key-transfer frame should carry the full 16-byte payload";

  char out[FRAME_LOG_HEX_BUFFER_SIZE];
  render_frame_hex_redacted(wire, len, out, sizeof(out));
  std::string rendered(out);

  EXPECT_NE(rendered.find("16 bytes masked"), std::string::npos);

  // Header stays visible.
  char header_hex[64];
  bytes_to_hex(wire, FRAME_MIN_SIZE, header_hex, sizeof(header_hex));
  EXPECT_EQ(rendered.rfind(header_hex, 0), 0u) << "header hex should be a prefix of the rendered text";

  // The encrypted payload bytes must never appear as hex, and the plaintext system key
  // must never appear anywhere in the rendered text.
  EXPECT_FALSE(text_contains_key_hex(rendered, wire + FRAME_MIN_SIZE, AES_KEY_SIZE))
      << "masked payload bytes must not leak into the rendered text";
  EXPECT_FALSE(contains_key_material(reinterpret_cast<const uint8_t *>(rendered.data()), rendered.size(),
                                     test::TEST_SYSTEM_KEY));
}

TEST(Redaction, RenderFrameHexRedacted_NonKeyFrameRendersFully) {
  IoFrame f{};
  ASSERT_TRUE(create_key_init(f, test::OWN_ID, test::DST_ID));
  uint8_t wire[FRAME_MAX_SIZE] = {0};
  uint8_t len = serialize(f, wire, sizeof(wire));

  char out[FRAME_LOG_HEX_BUFFER_SIZE];
  render_frame_hex_redacted(wire, len, out, sizeof(out));
  std::string rendered(out);
  EXPECT_EQ(rendered.find("masked"), std::string::npos);

  char full_hex[FRAME_LOG_HEX_BUFFER_SIZE];
  bytes_to_hex(wire, len, full_hex, sizeof(full_hex));
  EXPECT_EQ(rendered, std::string(full_hex));
}
