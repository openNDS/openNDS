/* FAS enrolment test vectors, made by the FAS PHP code - do not edit */
/* Inputs are fixed; values come from the FAS PHP code. All hex is lowercase. */

/* Router key (design note 4.2, E6): ikm = PBKDF2-HMAC-SHA256(master, "opennds/12 faskey pbkdf2", 50000, 32);
   key = HKDF-SHA256(ikm, salt "opennds/12 faskey salt", info "opennds/12 fas " gatewayhash ":" generation, 32), hex */
struct enrol_routerkey_vector { const char *master; const char *gatewayhash; int generation; const char *ikm; const char *key; };
static const struct enrol_routerkey_vector routerkey_vectors[] = {
	{"5ee73d7007dd8682cecfdbb9e2c3be07c7a9d7c10e229b74c4e1c66bfa8b3437", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", 1, "6950f3f01423fbad5768ec8eb3ff406b3b49241c290fde098660431487d3ad44", "becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25"},
	{"5ee73d7007dd8682cecfdbb9e2c3be07c7a9d7c10e229b74c4e1c66bfa8b3437", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", 2, "6950f3f01423fbad5768ec8eb3ff406b3b49241c290fde098660431487d3ad44", "f0c865a7c9ec4370e363a123333eecf784e75bcb5295ec7e086e78db31937380"},
	{"5ee73d7007dd8682cecfdbb9e2c3be07c7a9d7c10e229b74c4e1c66bfa8b3437", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", 17, "6950f3f01423fbad5768ec8eb3ff406b3b49241c290fde098660431487d3ad44", "4655a63e0a1643f59e6a46596ab84938310442a8c200914dde96656506e22547"},
	{"017207d0551df49bb8f342391ff53ed6a17ee60d2c2881b616de1b50e4790467", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", 1, "90e055249d99f36d82f282b212dfb8b500caec9b215ead90509dee552e9575de", "69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2"},
	{"017207d0551df49bb8f342391ff53ed6a17ee60d2c2881b616de1b50e4790467", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", 2, "90e055249d99f36d82f282b212dfb8b500caec9b215ead90509dee552e9575de", "a09c06f44f189754b858aec3162553ce97f7c991bd275d5ea1c7f1d8594198a4"},
	{"017207d0551df49bb8f342391ff53ed6a17ee60d2c2881b616de1b50e4790467", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", 17, "90e055249d99f36d82f282b212dfb8b500caec9b215ead90509dee552e9575de", "a351f3d7490f3fc9718c391bddfebed1e3000b910c341a4eccab87f6a68b3a46"},
	{"1234567890abcdefXYZ", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", 1, "b46e1d10f484d6409af2d51c6cb8b12b32374cdcac997e35acf86d3055af9c7e", "be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e"},
	{"1234567890abcdefXYZ", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", 2, "b46e1d10f484d6409af2d51c6cb8b12b32374cdcac997e35acf86d3055af9c7e", "28425271fbad1d8202046145d297e541e5f8b746f66678f257228a45b9623b33"},
	{"1234567890abcdefXYZ", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", 17, "b46e1d10f484d6409af2d51c6cb8b12b32374cdcac997e35acf86d3055af9c7e", "516b03dedb87dac6aab3e11e15f23401947619c270dd4935436e138d5531fe31"},
	{NULL, NULL, 0, NULL, NULL}
};

/* Key wrap (7.4). The router has router_sk; it gets reply. shared = X25519(router_sk, eph_pk) = X25519(eph_sk, router_pk);
   wrap_key = HKDF-SHA256(shared, salt "opennds/12 enrol salt", info "opennds/12 enrol wrap\n" gh "\n" rid "\n" eph_pk "\n" router_pk, 32);
   router_key (the 64 character lowercase hex text) = AES-256-GCM-decrypt(wrap_key, iv, ciphertext, tag, aad "opennds/12 enrol\n" gh "\n" rid). Secret keys are raw (unclamped) bytes: X25519 clamps them. */
struct enrol_wrap_vector { const char *gatewayname; const char *gatewayhash; const char *request_id; const char *router_sk; const char *router_pk; const char *eph_sk; const char *eph_pk; const char *shared; const char *wrap_key; const char *iv; const char *router_key; const char *ciphertext; const char *tag; const char *reply; };
static const struct enrol_wrap_vector wrap_vectors[] = {
	{"Cafe%20Test%20Node%3a020000005001%20", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "23b1f79cdeac96106f66cad18d9c3f10", "134f2f13ce425c3d06df8b25e984899eadde0421c8e954de2478789815e8cb5d", "842841ed0383dfc174d6816236492b73103d7f1dd45e16e2b3c4a5fe68f7d254", "8e106bd981bca3e0209630aaa29c2fa912944be791aff2c97844fc530e5a12d6", "bad5a5d589848e84129dd6993e99a7acc318677be673a478b6d4828301a9d079", "4dfa6f2e9c8945779844ed163d3ad8ae5ef1cd7495a839cc28fe2d0d22441b11", "7af79a7d7b5c612e38f31b13b7504e9393e51986b46333a7a1159794630d011d", "d1672047068cf7c04e84bdd7", "becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "0946f235370efe29c8488c893cccef54d62cb9e825f1ba0605019838c5b2285a7e15ba920237791914a1739cbbcadf39e29bcd9bf8ca72d1d1887b50cfff010a", "4459b7a0b0305ac9a0abbdbd96a94f8c", "approved bad5a5d589848e84129dd6993e99a7acc318677be673a478b6d4828301a9d079 d1672047068cf7c04e84bdd7 0946f235370efe29c8488c893cccef54d62cb9e825f1ba0605019838c5b2285a7e15ba920237791914a1739cbbcadf39e29bcd9bf8ca72d1d1887b50cfff010a 4459b7a0b0305ac9a0abbdbd96a94f8c"},
	{"Library%20Node%3a0200000051b3%20", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "81f138a567ffa49560a72dcac541e97b", "43192907e5eb7f4ef4e197882804ee70708b8f616c01644917e5d9c0b9afa20f", "d32503e8cb408150814f1dc87b0ae9ba8a4fa57c77553baec7a861aa9850552e", "403f9f59d180e4e4ba11051068b0fe3a735b2d9d26393951ea7c1bdc28b240bf", "4bd9f9b3a927210d7b6cc5daaebd01e625e3e165c3a80e5429d5e1b2ef8acb6c", "75aee59addfda17464a1483742b9f343e1dca8343f68aa3047060f515cbf0a27", "9e4887a4cc05197e44c7f2c31bacfbeb9d70ba7c552bc2ad850d7c74009aa62a", "936251935c0aac64cd74aa80", "69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "358c557c98010c3d17e28ecdb849111e798f01bf5efc27e72460f9db9793d3dd69ddced24e256567405e28756facce03c72fabd6e4fc3b4ea9af4462fb6a9fbe", "4bed9f3c3f13c054e0088f5f06b4c637", "approved 4bd9f9b3a927210d7b6cc5daaebd01e625e3e165c3a80e5429d5e1b2ef8acb6c 936251935c0aac64cd74aa80 358c557c98010c3d17e28ecdb849111e798f01bf5efc27e72460f9db9793d3dd69ddced24e256567405e28756facce03c72fabd6e4fc3b4ea9af4462fb6a9fbe 4bed9f3c3f13c054e0088f5f06b4c637"},
	{"X%20Node%3a02000000ffff%20", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "70117f50f85934ba673a7ee100c758ea", "36700d8f38695db195159721ba7e9da138fcd356b138208b5acffad6c8854a56", "ee6f0308840d8871bec183c6020ace9779d5b090a8805729070887ba1b4cf974", "752d72cc0d3f5dcd0dafa72434d1aa30a2e013772f90044eb7e219049dcef351", "69ceb42f9a48b8ad9648c7cdd5f9498d1aaeae2f8a1f0b661abc0e3cbcbcda2f", "5337703f7ab5fb0b7a8f98409f9b3ca84e62259309fa5d0adad2fcd403dc670c", "faab2086f08bc8099adc4df4d2d93994146ac72187b560a61836fb6c37e8be7b", "3fe649da96f73b7d6eec6afd", "be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "a14c00a880a9b37f33096a3a09327c718c45efc374bf758d8cf7ef5ddd03a790097db4503aa4fbe990b408a6849e5dfccf7975325faea50d80e8414cf5d42b81", "cb7673c2b255f71307af54de7a18e330", "approved 69ceb42f9a48b8ad9648c7cdd5f9498d1aaeae2f8a1f0b661abc0e3cbcbcda2f 3fe649da96f73b7d6eec6afd a14c00a880a9b37f33096a3a09327c718c45efc374bf758d8cf7ef5ddd03a790097db4503aa4fbe990b408a6849e5dfccf7975325faea50d80e8414cf5d42b81 cb7673c2b255f71307af54de7a18e330"},
	{NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}
};

/* Pairing code (7.2): first 4 bytes of SHA-256("opennds/12 pairing\n" gh "\n" rid "\n" pubkey "\n" fas_nonce), big endian, mod 100000000, "dddd dddd" */
struct enrol_pairing_vector { const char *gatewayhash; const char *request_id; const char *pubkey; const char *fas_nonce; const char *code; };
static const struct enrol_pairing_vector pairing_vectors[] = {
	{"5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "23b1f79cdeac96106f66cad18d9c3f10", "842841ed0383dfc174d6816236492b73103d7f1dd45e16e2b3c4a5fe68f7d254", "4549aa14c0914f22144380e62ff073ee", "7934 6359"},
	{"bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "81f138a567ffa49560a72dcac541e97b", "d32503e8cb408150814f1dc87b0ae9ba8a4fa57c77553baec7a861aa9850552e", "0b8996c90045e3224fc2ae956e4a8970", "1051 7661"},
	{"a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "70117f50f85934ba673a7ee100c758ea", "ee6f0308840d8871bec183c6020ace9779d5b090a8805729070887ba1b4cf974", "b3da00353730a763f030fc510a527863", "2703 8649"},
	{"5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "23b1f79cdeac96106f66cad18d9c3f10", "842841ed0383dfc174d6816236492b73103d7f1dd45e16e2b3c4a5fe68f7d254", "382f5471dc489f488d52a92ac1878bd2", "0083 0751"},
	{NULL, NULL, NULL, NULL, NULL}
};

/* authmac of confirm and status (7, as faskey_sign_v11): HMAC-SHA256(key, action "\n" gatewayhash "\n" payload_b64) */
struct enrol_authmac_vector { const char *key; const char *action; const char *gatewayhash; const char *payload; const char *mac; };
static const struct enrol_authmac_vector authmac_vectors[] = {
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "confirm", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "cmVxdWVzdF9pZD0yM2IxZjc5Y2RlYWM5NjEwNmY2NmNhZDE4ZDljM2YxMCwgdGltZT0xNzk2MDA4MDQ1LCA=", "03db0f34ffd9c276f7231528c40426dd996f172c4a9a31a4801a47fa14fd7c74"},
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "status", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "bm9uY2U9ZGEzMzE2MzMzYjZmNWRlOGUzMDU4NDU4MjE1NDc5NTksIHRpbWU9MTc5NjAwODA0NSwgdmVyc2lvbj0xMi4wLjAsIA==", "b8d6ab446be436436f6460d7e62295c559d3dcb3b68cb4eb7fab409ee39ddc75"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "confirm", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "cmVxdWVzdF9pZD04MWYxMzhhNTY3ZmZhNDk1NjBhNzJkY2FjNTQxZTk3YiwgdGltZT0xNzk2MDA4MDQ1LCA=", "fe26a35a073b7e1eb57dc9e04a27a579e19a41596181294ba71680c9620f074d"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "status", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "bm9uY2U9NzliOTkyOTRmZjUxODVhNzQ4ZGVjNDgxMjA3YjQzNmMsIHRpbWU9MTc5NjAwODA0NSwgdmVyc2lvbj0xMi4wLjAsIA==", "5c8ac4873171dd4664572088a52075841a4db8fad4f0b4fe96421f1c4c5bae7c"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "confirm", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "cmVxdWVzdF9pZD03MDExN2Y1MGY4NTkzNGJhNjczYTdlZTEwMGM3NThlYSwgdGltZT0xNzk2MDA4MDQ1LCA=", "325b4484e0cb8dcae2215198071650656f0a59aece813928edd1c8a3a99c9fba"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "status", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "bm9uY2U9NTM2MTM5ZjY0OGU0NmEyNGM3ZWFhZmQ5ZTg4ZjJiNjAsIHRpbWU9MTc5NjAwODA0NSwgdmVyc2lvbj0xMi4wLjAsIA==", "d0c0cd7ada33b8a691b3946f6fed576806db419d12692429c6e818f9a4fdda0c"},
	{NULL, NULL, NULL, NULL, NULL}
};

/* Status reply (7.6): "<word> <sig>", sig = HMAC-SHA256(key, word "\n" gatewayhash "\n" nonce) */
struct enrol_status_vector { const char *key; const char *word; const char *gatewayhash; const char *nonce; const char *sig; };
static const struct enrol_status_vector status_vectors[] = {
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "ok", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "da3316333b6f5de8e305845821547959", "06611d3387b9399ff47ed80a3ad62b22b6d8be88cb040ee7e958e65c9c04637e"},
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "disabled", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "da3316333b6f5de8e305845821547959", "3f3e768e58d1386d4bb9bfa43a17c0d8d236936cb1e25b925606c17a185b00ad"},
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "unknown", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "da3316333b6f5de8e305845821547959", "748d6078385413892881a5a6a83764e38e571b9d1b9765a293f625ba72a3f2b9"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "ok", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "79b99294ff5185a748dec481207b436c", "95abc707ba782b15f927aa8bfeae60b7eeee67b75b2d39958e6d47ae8b6c3730"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "disabled", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "79b99294ff5185a748dec481207b436c", "29564133a2eddf55c7ba9448de9bcf7b1ba8cadc605e7e6e974d91d1b8e6819e"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "unknown", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "79b99294ff5185a748dec481207b436c", "beb7d2deaa3f71a3ed61cb42cbf637b12c9743ffa6eadbcfc076c7a65bf2145d"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "ok", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "536139f648e46a24c7eaafd9e88f2b60", "5087ccd9300e6c1a33be4c8f58bc56409824ebb00b60a63b8266c7e2eafe8786"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "disabled", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "536139f648e46a24c7eaafd9e88f2b60", "04903a72b8d27057bcf7c7ab254d227743791edd7204bb13e74405d14c21fe7e"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "unknown", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "536139f648e46a24c7eaafd9e88f2b60", "a3cb002401a573514e45fa31f64a86c89a1e47c2f1cab4f563785f585849580e"},
	{NULL, NULL, NULL, NULL, NULL}
};

/* Level 3/4 poll reply for a disabled router (7.6, E8): HTTP 200 "disabled <sig>", sig = HMAC-SHA256(key, "disabled\n" gatewayhash) */
struct enrol_disabled_vector { const char *key; const char *gatewayhash; const char *sig; };
static const struct enrol_disabled_vector disabled_vectors[] = {
	{"becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490", "6fa9d4e7e707f3d18dc4060b7629edaa89944089990403e601419273c0fcdc49"},
	{"69cb29dee53e61078e2c11f91cc49dd5b9df1da15dd656892759be4060e2c4f2", "bfb4cb04cdbf437bd22846b3d62c608d257e62f7f9603a888d7640e13566b310", "9f49271d143fa53172e4819575bbda0f0fdc4f16d3409a3ebe0a70a89b2a9b0a"},
	{"be6aeac8539ea95e88d224f26479b1b97f0a2be8b4ebb900edcfda88bdb5c70e", "a28f85a05547d32a6ed0008280710cb0e8af330386addd6d4bbe2f00ea0fcc6c", "a2a848bcd257a849bbeb9b56fa3378e7a864b73e69a3dfc1d7c4eb06caf770b3"},
	{NULL, NULL, NULL}
};
