/**
 * @file types.h
 * @brief Core type definitions, enumerations, and data structures for the Decoder library.
 *
 * This header defines all public types used across the Decoder API:
 * version constants, status codes, General Category, Normalization Forms,
 * Script identifiers, break properties (Grapheme/Word/Sentence),
 * confusable types, and iterator/result structures.
 *
 * Included automatically by all other decoder headers.
 */
#ifndef DECODER_TYPES_H
#define DECODER_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 *  Compile-Time Constants
 * ═══════════════════════════════════════════════════════════════════════════ */

/** @brief Library major version. */
#define DECODER_VERSION_MAJOR 1
/** @brief Library minor version. */
#define DECODER_VERSION_MINOR 1
/** @brief Library patch version. */
#define DECODER_VERSION_PATCH 0
/** @brief Library version as a string (e.g. "1.1.0"). */
#define DECODER_VERSION_STRING "1.1.0"
/** @brief Unicode Standard version supported (e.g. "18.0.0"). */
#define DECODER_STANDARD_VERSION "18.0.0"
/** @brief Full version string including Unicode version. */
#define DECODER_VERSION_FULL "1.1.0 (Unicode 18.0)"

/**
 * @brief Compile-time version check macro.
 *
 * Evaluates to true if the library version is at least major.minor.patch.
 *
 * @code
 * #if DECODER_VERSION_CHECK(1, 1, 0)
 *   // Use features from v1.1.0+
 * #endif
 * @endcode
 */
#define DECODER_VERSION_CHECK(major, minor, patch)                            \
    ((DECODER_VERSION_MAJOR > (major)) ||                                     \
     (DECODER_VERSION_MAJOR == (major) && DECODER_VERSION_MINOR > (minor)) || \
     (DECODER_VERSION_MAJOR == (major) && DECODER_VERSION_MINOR == (minor) && \
      DECODER_VERSION_PATCH >= (patch)))

/** @brief Set to 1 if SIMD acceleration is compiled in. */
#define DECODER_FEATURE_SIMD 1
/** @brief Set to 1 if parallel (multi-threaded) operations are compiled in. */
#define DECODER_FEATURE_PARALLEL 1
/** @brief Sentinel value indicating "no block" in block queries. */
#define DECODER_BLOCK_NO_BLOCK 0

/* ═══════════════════════════════════════════════════════════════════════════
 *  Status Codes
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Return status codes for decoder functions.
 *
 * All functions that can fail return a decoder_status_t. Success is 0;
 * errors are negative values. Use decoder_error_message() to get a
 * human-readable description.
 */
typedef enum {
    DECODER_SUCCESS = 0,                  /**< Operation completed successfully. */
    DECODER_ERROR_INVALID_INPUT = -1,     /**< Input pointer is NULL or input is malformed. */
    DECODER_ERROR_BUFFER_TOO_SMALL = -2,  /**< Output buffer is too small; the output length
                                               holds the length needed (docs/API.md). */
    DECODER_ERROR_INVALID_UTF8 = -3,      /**< Input is not valid UTF-8. */
    DECODER_ERROR_INVALID_UTF16 = -4,     /**< Input is not valid UTF-16. */
    DECODER_ERROR_INVALID_CODEPOINT = -5, /**< Code point is out of range or a surrogate. */
    DECODER_ERROR_OUT_OF_MEMORY = -6,     /**< Memory allocation failed. */
    DECODER_ERROR_INVALID_ARGUMENT = -7,  /**< Invalid argument value. */
    DECODER_ERROR_OVERFLOW = -8,          /**< A limit no buffer capacity cures: a size
                                               that overflows, the stream's 256-byte hold. */
    DECODER_ERROR_NOT_FOUND = -9,         /**< Requested item not found. */
    DECODER_ERROR_UNSUPPORTED = -10       /**< Well-formed input the library does not implement
                                               (a collation rule it has no support for). */
} decoder_status_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  General Category (UAX #44, §5.7.1)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Unicode General Category values.
 *
 * Each code point has exactly one General Category. The two-letter
 * abbreviation is shown in brackets for reference.
 */
typedef enum {
    DECODER_CATEGORY_UNASSIGNED = 0,        /**< [Cn] Not assigned. */
    DECODER_CATEGORY_UPPERCASE_LETTER,      /**< [Lu] Uppercase letter. */
    DECODER_CATEGORY_LOWERCASE_LETTER,      /**< [Ll] Lowercase letter. */
    DECODER_CATEGORY_TITLECASE_LETTER,      /**< [Lt] Titlecase letter (e.g. Dž). */
    DECODER_CATEGORY_MODIFIER_LETTER,       /**< [Lm] Modifier letter. */
    DECODER_CATEGORY_OTHER_LETTER,          /**< [Lo] Other letter (e.g. CJK ideographs). */
    DECODER_CATEGORY_NONSPACING_MARK,       /**< [Mn] Non-spacing combining mark. */
    DECODER_CATEGORY_SPACING_MARK,          /**< [Mc] Spacing combining mark. */
    DECODER_CATEGORY_ENCLOSING_MARK,        /**< [Me] Enclosing combining mark. */
    DECODER_CATEGORY_DECIMAL_NUMBER,        /**< [Nd] Decimal digit. */
    DECODER_CATEGORY_LETTER_NUMBER,         /**< [Nl] Letter number (e.g. Roman numerals). */
    DECODER_CATEGORY_OTHER_NUMBER,          /**< [No] Other number (e.g. fractions). */
    DECODER_CATEGORY_CONNECTOR_PUNCTUATION, /**< [Pc] Connector (e.g. underscore). */
    DECODER_CATEGORY_DASH_PUNCTUATION,      /**< [Pd] Dash. */
    DECODER_CATEGORY_OPEN_PUNCTUATION,      /**< [Ps] Open bracket. */
    DECODER_CATEGORY_CLOSE_PUNCTUATION,     /**< [Pe] Close bracket. */
    DECODER_CATEGORY_INITIAL_PUNCTUATION,   /**< [Pi] Initial quote. */
    DECODER_CATEGORY_FINAL_PUNCTUATION,     /**< [Pf] Final quote. */
    DECODER_CATEGORY_OTHER_PUNCTUATION,     /**< [Po] Other punctuation. */
    DECODER_CATEGORY_MATH_SYMBOL,           /**< [Sm] Math symbol. */
    DECODER_CATEGORY_CURRENCY_SYMBOL,       /**< [Sc] Currency symbol. */
    DECODER_CATEGORY_MODIFIER_SYMBOL,       /**< [Sk] Modifier symbol. */
    DECODER_CATEGORY_OTHER_SYMBOL,          /**< [So] Other symbol. */
    DECODER_CATEGORY_SPACE_SEPARATOR,       /**< [Zs] Space separator. */
    DECODER_CATEGORY_LINE_SEPARATOR,        /**< [Zl] Line separator (U+2028). */
    DECODER_CATEGORY_PARAGRAPH_SEPARATOR,   /**< [Zp] Paragraph separator (U+2029). */
    DECODER_CATEGORY_CONTROL,               /**< [Cc] Control character. */
    DECODER_CATEGORY_FORMAT,                /**< [Cf] Format character (e.g. ZWJ, ZWNJ). */
    DECODER_CATEGORY_SURROGATE,             /**< [Cs] Surrogate (not a scalar value). */
    DECODER_CATEGORY_PRIVATE_USE,           /**< [Co] Private use. */
    DECODER_CATEGORY_COUNT                  /**< The number of values (30); not a category. */
} decoder_category_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Binary properties (UAX #44, §5.7.2)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief The UCD binary properties with data in the files decoder reads.
 *
 * One value per binary property of PropertyAliases.txt, named as there
 * (long name). Deprecated properties with data (Grapheme_Link, Expands_On_*) are
 * included. Not provided: kEH_NoMirror / kEH_NoRotate (Unihan data).
 */
typedef enum {
    /* PropList.txt */
    DECODER_BINARY_PROPERTY_WHITE_SPACE = 0, /**< White_Space */
    DECODER_BINARY_PROPERTY_BIDI_CONTROL, /**< Bidi_Control */
    DECODER_BINARY_PROPERTY_JOIN_CONTROL, /**< Join_Control */
    DECODER_BINARY_PROPERTY_DASH, /**< Dash */
    DECODER_BINARY_PROPERTY_HYPHEN, /**< Hyphen */
    DECODER_BINARY_PROPERTY_QUOTATION_MARK, /**< Quotation_Mark */
    DECODER_BINARY_PROPERTY_TERMINAL_PUNCTUATION, /**< Terminal_Punctuation */
    DECODER_BINARY_PROPERTY_OTHER_MATH, /**< Other_Math */
    DECODER_BINARY_PROPERTY_HEX_DIGIT, /**< Hex_Digit */
    DECODER_BINARY_PROPERTY_ASCII_HEX_DIGIT, /**< ASCII_Hex_Digit */
    DECODER_BINARY_PROPERTY_OTHER_ALPHABETIC, /**< Other_Alphabetic */
    DECODER_BINARY_PROPERTY_IDEOGRAPHIC, /**< Ideographic */
    DECODER_BINARY_PROPERTY_DIACRITIC, /**< Diacritic */
    DECODER_BINARY_PROPERTY_EXTENDER, /**< Extender */
    DECODER_BINARY_PROPERTY_OTHER_LOWERCASE, /**< Other_Lowercase */
    DECODER_BINARY_PROPERTY_OTHER_UPPERCASE, /**< Other_Uppercase */
    DECODER_BINARY_PROPERTY_NONCHARACTER_CODE_POINT, /**< Noncharacter_Code_Point */
    DECODER_BINARY_PROPERTY_OTHER_GRAPHEME_EXTEND, /**< Other_Grapheme_Extend */
    DECODER_BINARY_PROPERTY_IDS_BINARY_OPERATOR, /**< IDS_Binary_Operator */
    DECODER_BINARY_PROPERTY_IDS_TRINARY_OPERATOR, /**< IDS_Trinary_Operator */
    DECODER_BINARY_PROPERTY_IDS_UNARY_OPERATOR, /**< IDS_Unary_Operator */
    DECODER_BINARY_PROPERTY_RADICAL, /**< Radical */
    DECODER_BINARY_PROPERTY_UNIFIED_IDEOGRAPH, /**< Unified_Ideograph */
    DECODER_BINARY_PROPERTY_OTHER_DEFAULT_IGNORABLE_CODE_POINT, /**< Other_Default_Ignorable_Code_Point */
    DECODER_BINARY_PROPERTY_DEPRECATED, /**< Deprecated */
    DECODER_BINARY_PROPERTY_SOFT_DOTTED, /**< Soft_Dotted */
    DECODER_BINARY_PROPERTY_LOGICAL_ORDER_EXCEPTION, /**< Logical_Order_Exception */
    DECODER_BINARY_PROPERTY_OTHER_ID_START, /**< Other_ID_Start */
    DECODER_BINARY_PROPERTY_OTHER_ID_CONTINUE, /**< Other_ID_Continue */
    DECODER_BINARY_PROPERTY_ID_COMPAT_MATH_CONTINUE, /**< ID_Compat_Math_Continue */
    DECODER_BINARY_PROPERTY_ID_COMPAT_MATH_START, /**< ID_Compat_Math_Start */
    DECODER_BINARY_PROPERTY_SENTENCE_TERMINAL, /**< Sentence_Terminal */
    DECODER_BINARY_PROPERTY_VARIATION_SELECTOR, /**< Variation_Selector */
    DECODER_BINARY_PROPERTY_PATTERN_WHITE_SPACE, /**< Pattern_White_Space */
    DECODER_BINARY_PROPERTY_PATTERN_SYNTAX, /**< Pattern_Syntax */
    DECODER_BINARY_PROPERTY_PREPENDED_CONCATENATION_MARK, /**< Prepended_Concatenation_Mark */
    DECODER_BINARY_PROPERTY_REGIONAL_INDICATOR, /**< Regional_Indicator */
    DECODER_BINARY_PROPERTY_MODIFIER_COMBINING_MARK, /**< Modifier_Combining_Mark */
    /* DerivedCoreProperties.txt */
    DECODER_BINARY_PROPERTY_MATH, /**< Math */
    DECODER_BINARY_PROPERTY_ALPHABETIC, /**< Alphabetic */
    DECODER_BINARY_PROPERTY_LOWERCASE, /**< Lowercase */
    DECODER_BINARY_PROPERTY_UPPERCASE, /**< Uppercase */
    DECODER_BINARY_PROPERTY_CASED, /**< Cased */
    DECODER_BINARY_PROPERTY_CASE_IGNORABLE, /**< Case_Ignorable */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_LOWERCASED, /**< Changes_When_Lowercased */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_UPPERCASED, /**< Changes_When_Uppercased */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_TITLECASED, /**< Changes_When_Titlecased */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_CASEFOLDED, /**< Changes_When_Casefolded */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_CASEMAPPED, /**< Changes_When_Casemapped */
    DECODER_BINARY_PROPERTY_ID_START, /**< ID_Start */
    DECODER_BINARY_PROPERTY_ID_CONTINUE, /**< ID_Continue */
    DECODER_BINARY_PROPERTY_XID_START, /**< XID_Start */
    DECODER_BINARY_PROPERTY_XID_CONTINUE, /**< XID_Continue */
    DECODER_BINARY_PROPERTY_DEFAULT_IGNORABLE_CODE_POINT, /**< Default_Ignorable_Code_Point */
    DECODER_BINARY_PROPERTY_GRAPHEME_EXTEND, /**< Grapheme_Extend */
    DECODER_BINARY_PROPERTY_GRAPHEME_BASE, /**< Grapheme_Base */
    DECODER_BINARY_PROPERTY_GRAPHEME_LINK, /**< Grapheme_Link */
    /* emoji/emoji-data.txt */
    DECODER_BINARY_PROPERTY_EMOJI, /**< Emoji */
    DECODER_BINARY_PROPERTY_EMOJI_PRESENTATION, /**< Emoji_Presentation */
    DECODER_BINARY_PROPERTY_EMOJI_MODIFIER, /**< Emoji_Modifier */
    DECODER_BINARY_PROPERTY_EMOJI_MODIFIER_BASE, /**< Emoji_Modifier_Base */
    DECODER_BINARY_PROPERTY_EMOJI_COMPONENT, /**< Emoji_Component */
    DECODER_BINARY_PROPERTY_EXTENDED_PICTOGRAPHIC, /**< Extended_Pictographic */
    /* UnicodeData.txt (field 9) */
    DECODER_BINARY_PROPERTY_BIDI_MIRRORED, /**< Bidi_Mirrored */
    /* CompositionExclusions.txt */
    DECODER_BINARY_PROPERTY_COMPOSITION_EXCLUSION, /**< Composition_Exclusion */
    /* DerivedNormalizationProps.txt */
    DECODER_BINARY_PROPERTY_FULL_COMPOSITION_EXCLUSION, /**< Full_Composition_Exclusion */
    DECODER_BINARY_PROPERTY_CHANGES_WHEN_NFKC_CASEFOLDED, /**< Changes_When_NFKC_Casefolded */
    DECODER_BINARY_PROPERTY_EXPANDS_ON_NFC, /**< Expands_On_NFC */
    DECODER_BINARY_PROPERTY_EXPANDS_ON_NFD, /**< Expands_On_NFD */
    DECODER_BINARY_PROPERTY_EXPANDS_ON_NFKC, /**< Expands_On_NFKC */
    DECODER_BINARY_PROPERTY_EXPANDS_ON_NFKD, /**< Expands_On_NFKD */
    DECODER_BINARY_PROPERTY_COUNT /**< Number of values (sentinel, not a property). */
} decoder_binary_property_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Properties by name (UAX #44, §5.8–5.9)
 * ═══════════════════════════════════════════════════════════════════════════ */

/** @brief The properties decoder_property_lookup() resolves. */
typedef enum {
    DECODER_PROPERTY_BINARY = 1,            /**< value: decoder_binary_property_t */
    DECODER_PROPERTY_GENERAL_CATEGORY = 2,  /**< value: mask, bit decoder_category_t per member */
    DECODER_PROPERTY_SCRIPT = 3,            /**< value: decoder_script_t */
    DECODER_PROPERTY_SCRIPT_EXTENSIONS = 4, /**< value: decoder_script_t */
    DECODER_PROPERTY_LINE_BREAK = 5,              /**< value: decoder_line_break_class_t */
    DECODER_PROPERTY_GRAPHEME_CLUSTER_BREAK = 6,  /**< value: decoder_grapheme_break_t */
    DECODER_PROPERTY_WORD_BREAK = 7,              /**< value: decoder_word_break_t */
    DECODER_PROPERTY_SENTENCE_BREAK = 8,          /**< value: decoder_sentence_break_t */
    DECODER_PROPERTY_HANGUL_SYLLABLE_TYPE = 9,    /**< value: decoder_hangul_syllable_type_t */
    DECODER_PROPERTY_JOINING_TYPE = 10,           /**< value: decoder_joining_type_t */
    DECODER_PROPERTY_JOINING_GROUP = 11,          /**< value: decoder_joining_group_t */
    DECODER_PROPERTY_DECOMPOSITION_TYPE = 12,     /**< value: decoder_decomposition_type_t */
    DECODER_PROPERTY_EAST_ASIAN_WIDTH = 13,       /**< value: decoder_east_asian_width_t */
    DECODER_PROPERTY_BIDI_CLASS = 14,             /**< value: decoder_bidi_class_t */
    DECODER_PROPERTY_VERTICAL_ORIENTATION = 15,   /**< value: decoder_vertical_orientation_t */
    DECODER_PROPERTY_INDIC_SYLLABIC_CATEGORY = 16, /**< value: decoder_indic_syllabic_category_t */
    DECODER_PROPERTY_INDIC_POSITIONAL_CATEGORY = 17, /**< value: decoder_indic_positional_category_t */
    DECODER_PROPERTY_INDIC_CONJUNCT_BREAK = 18,    /**< value: decoder_indic_conjunct_break_t */
    DECODER_PROPERTY_NUMERIC_TYPE = 19,            /**< value: decoder_numeric_type_t */
    DECODER_PROPERTY_BIDI_PAIRED_BRACKET_TYPE = 20, /**< value: decoder_bidi_bracket_type_t */
    DECODER_PROPERTY_NFC_QUICK_CHECK = 21,         /**< value: decoder_quick_check_t */
    DECODER_PROPERTY_NFD_QUICK_CHECK = 22,         /**< value: decoder_quick_check_t */
    DECODER_PROPERTY_NFKC_QUICK_CHECK = 23,        /**< value: decoder_quick_check_t */
    DECODER_PROPERTY_NFKD_QUICK_CHECK = 24,        /**< value: decoder_quick_check_t */
    DECODER_PROPERTY_CANONICAL_COMBINING_CLASS = 25, /**< value: the class, 0..254 */
    DECODER_PROPERTY_AGE = 26,  /**< value: major << 8 | minor of the version a code point
                                     was assigned in (not "or earlier"); 0: Unassigned */
    DECODER_PROPERTY_BLOCK = 27 /**< value: decoder_block_t (0: No_Block) */
} decoder_property_kind_t;

/**
 * @brief A property value as a set of code points: `Script=Greek`,
 *        `gc=L`, `Alphabetic=No`. Plain data: copy it, keep it, no cleanup.
 */
typedef struct {
    decoder_property_kind_t kind;
    uint32_t value;
    bool negated; /**< binary property with the value No (N, F, False) */
} decoder_property_t;

/** @brief How names are compared. */
typedef enum {
    DECODER_NAME_EXACT = 0, /**< exactly as in the alias files (case-sensitive) */
    DECODER_NAME_LOOSE = 1  /**< UAX44-LM3: case, spaces, '_', '-' and an initial "is" ignored */
} decoder_name_matching_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  East Asian Width (UAX #11)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Unicode East_Asian_Width property values.
 */
typedef enum {
    DECODER_EAW_NEUTRAL = 0,   /**< [N] Neutral. */
    DECODER_EAW_NARROW = 1,    /**< [Na] Narrow. */
    DECODER_EAW_AMBIGUOUS = 2, /**< [A] Ambiguous. */
    DECODER_EAW_HALFWIDTH = 3, /**< [H] Halfwidth. */
    DECODER_EAW_WIDE = 4,      /**< [W] Wide. */
    DECODER_EAW_FULLWIDTH = 5  /**< [F] Fullwidth. */
} decoder_east_asian_width_t;

/**
 * @brief Unicode Vertical_Orientation property values (UAX #50): how a
 *        character is drawn in vertical text.
 */
typedef enum {
    DECODER_VO_ROTATED = 0,             /**< [R] Rotated 90 degrees clockwise. */
    DECODER_VO_UPRIGHT = 1,             /**< [U] Upright, as in horizontal text. */
    DECODER_VO_TRANSFORMED_UPRIGHT = 2, /**< [Tu] Transformed glyph, else upright. */
    DECODER_VO_TRANSFORMED_ROTATED = 3  /**< [Tr] Transformed glyph, else rotated. */
} decoder_vertical_orientation_t;

/**
 * @brief East_Asian_Spacing (UTR #59, a draft): where automatic spacing goes
 *        between East Asian scripts and Latin letters and digits.
 */
typedef enum {
    DECODER_EAS_OTHER = 0,      /**< [O] no spacing (most symbols and punctuation, spaces) */
    DECODER_EAS_WIDE = 1,       /**< [W] East Asian script (Han, Kana, Hangul, ...) */
    DECODER_EAS_NARROW = 2,     /**< [N] spaced from W (Latin letters, digits) */
    DECODER_EAS_CONDITIONAL = 3 /**< [C] N in Chinese, else O (%, #, ...) */
} decoder_east_asian_spacing_t;

/**
 * @brief UTS #39 Identifier_Status (IdentifierStatus.txt): whether a
 *        character is in the General Security Profile for identifiers.
 */
typedef enum {
    DECODER_IDENTIFIER_RESTRICTED = 0, /**< Not in the profile (the default). */
    DECODER_IDENTIFIER_ALLOWED = 1     /**< In the General Security Profile. */
} decoder_identifier_status_t;

/**
 * @brief UTS #39 Identifier_Type values (IdentifierType.txt), as bits: a code
 *        point has one or more (decoder_get_identifier_type returns the set).
 */
typedef enum {
    DECODER_IDENTIFIER_TYPE_NOT_CHARACTER = 1u << 0,
    DECODER_IDENTIFIER_TYPE_DEPRECATED = 1u << 1,
    DECODER_IDENTIFIER_TYPE_DEFAULT_IGNORABLE = 1u << 2,
    DECODER_IDENTIFIER_TYPE_NOT_NFKC = 1u << 3,
    DECODER_IDENTIFIER_TYPE_NOT_XID = 1u << 4,
    DECODER_IDENTIFIER_TYPE_EXCLUSION = 1u << 5,
    DECODER_IDENTIFIER_TYPE_OBSOLETE = 1u << 6,
    DECODER_IDENTIFIER_TYPE_TECHNICAL = 1u << 7,
    DECODER_IDENTIFIER_TYPE_UNCOMMON_USE = 1u << 8,
    DECODER_IDENTIFIER_TYPE_LIMITED_USE = 1u << 9,
    DECODER_IDENTIFIER_TYPE_INCLUSION = 1u << 10,
    DECODER_IDENTIFIER_TYPE_RECOMMENDED = 1u << 11
} decoder_identifier_type_t;

/**
 * @brief Unicode Bidi_Class property values (UAX #9, DerivedBidiClass.txt).
 */
typedef enum {
    DECODER_BIDI_L = 0,    /**< Left_To_Right */
    DECODER_BIDI_R = 1,    /**< Right_To_Left */
    DECODER_BIDI_AL = 2,   /**< Arabic_Letter */
    DECODER_BIDI_EN = 3,   /**< European_Number */
    DECODER_BIDI_ES = 4,   /**< European_Separator */
    DECODER_BIDI_ET = 5,   /**< European_Terminator */
    DECODER_BIDI_AN = 6,   /**< Arabic_Number */
    DECODER_BIDI_CS = 7,   /**< Common_Separator */
    DECODER_BIDI_NSM = 8,  /**< Nonspacing_Mark */
    DECODER_BIDI_BN = 9,   /**< Boundary_Neutral */
    DECODER_BIDI_B = 10,   /**< Paragraph_Separator */
    DECODER_BIDI_S = 11,   /**< Segment_Separator */
    DECODER_BIDI_WS = 12,  /**< White_Space */
    DECODER_BIDI_ON = 13,  /**< Other_Neutral */
    DECODER_BIDI_LRE = 14, /**< Left_To_Right_Embedding */
    DECODER_BIDI_LRO = 15, /**< Left_To_Right_Override */
    DECODER_BIDI_RLE = 16, /**< Right_To_Left_Embedding */
    DECODER_BIDI_RLO = 17, /**< Right_To_Left_Override */
    DECODER_BIDI_PDF = 18, /**< Pop_Directional_Format */
    DECODER_BIDI_LRI = 19, /**< Left_To_Right_Isolate */
    DECODER_BIDI_RLI = 20, /**< Right_To_Left_Isolate */
    DECODER_BIDI_FSI = 21, /**< First_Strong_Isolate */
    DECODER_BIDI_PDI = 22  /**< Pop_Directional_Isolate */
} decoder_bidi_class_t;

/** @brief Bidi_Paired_Bracket_Type (BidiBrackets.txt). */
typedef enum {
    DECODER_BIDI_BRACKET_NONE = 0,
    DECODER_BIDI_BRACKET_OPEN = 1,
    DECODER_BIDI_BRACKET_CLOSE = 2
} decoder_bidi_bracket_type_t;

/** @brief Paragraph direction for the bidi algorithm. */
typedef enum {
    DECODER_BIDI_DIRECTION_AUTO = 0, /**< P2-P3: the first strong character, else LTR. */
    DECODER_BIDI_DIRECTION_LTR = 1,  /**< Paragraph embedding level 0. */
    DECODER_BIDI_DIRECTION_RTL = 2   /**< Paragraph embedding level 1. */
} decoder_bidi_direction_t;

/**
 * @brief Numeric_Type (UAX #44): what kind of number a code point is.
 */
typedef enum {
    DECODER_NUMERIC_NONE = 0, /**< Not a number. */
    DECODER_NUMERIC_DECIMAL,  /**< [De] Decimal digit (gc=Nd): 0-9 in a decimal system. */
    DECODER_NUMERIC_DIGIT,    /**< [Di] Digit not in a decimal system (superscripts, ①). */
    DECODER_NUMERIC_NUMERIC   /**< [Nu] Other numbers: fractions, Roman numerals, CJK. */
} decoder_numeric_type_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Normalization (UAX #15)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Unicode Normalization Forms.
 * @see https://unicode.org/reports/tr15/
 */
typedef enum {
    DECODER_NFC = 0,  /**< Canonical Decomposition, followed by Canonical Composition. */
    DECODER_NFD = 1,  /**< Canonical Decomposition. */
    DECODER_NFKC = 2, /**< Compatibility Decomposition, followed by Canonical Composition. */
    DECODER_NFKD = 3  /**< Compatibility Decomposition. */
} decoder_normalization_form_t;

/**
 * @brief Quick Check result for normalization tests.
 *
 * Used by decoder_quick_check() to provide a fast (but possibly inconclusive)
 * answer about whether a string is normalized.
 */
typedef enum {
    DECODER_MAYBE = 0, /**< Inconclusive; a full check is needed. */
    DECODER_YES,       /**< Definitely normalized. */
    DECODER_NO         /**< Definitely not normalized. */
} decoder_quick_check_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Script (UAX #24)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Unicode Script property values (UAX #24).
 *
 * Covers every Script value of the data (Scripts.txt). The special values
 * Common and Inherited are used for characters shared across scripts
 * (e.g. digits, combining marks).
 */
typedef enum {
    DECODER_SCRIPT_UNKNOWN = 0,
    DECODER_SCRIPT_COMMON, /**< Characters used by multiple scripts (e.g. digits, punctuation). */
    DECODER_SCRIPT_INHERITED, /**< Combining marks that inherit the script of their base. */
    DECODER_SCRIPT_LATIN,
    DECODER_SCRIPT_GREEK,
    DECODER_SCRIPT_CYRILLIC,
    DECODER_SCRIPT_ARMENIAN,
    DECODER_SCRIPT_HEBREW,
    DECODER_SCRIPT_ARABIC,
    DECODER_SCRIPT_SYRIAC,
    DECODER_SCRIPT_THAANA,
    DECODER_SCRIPT_DEVANAGARI,
    DECODER_SCRIPT_BENGALI,
    DECODER_SCRIPT_GURMUKHI,
    DECODER_SCRIPT_GUJARATI,
    DECODER_SCRIPT_ORIYA,
    DECODER_SCRIPT_TAMIL,
    DECODER_SCRIPT_TELUGU,
    DECODER_SCRIPT_KANNADA,
    DECODER_SCRIPT_MALAYALAM,
    DECODER_SCRIPT_SINHALA,
    DECODER_SCRIPT_THAI,
    DECODER_SCRIPT_LAO,
    DECODER_SCRIPT_TIBETAN,
    DECODER_SCRIPT_MYANMAR,
    DECODER_SCRIPT_GEORGIAN,
    DECODER_SCRIPT_HANGUL,
    DECODER_SCRIPT_ETHIOPIC,
    DECODER_SCRIPT_CHEROKEE,
    DECODER_SCRIPT_CANADIAN_ABORIGINAL,
    DECODER_SCRIPT_OGHAM,
    DECODER_SCRIPT_RUNIC,
    DECODER_SCRIPT_KHMER,
    DECODER_SCRIPT_MONGOLIAN,
    DECODER_SCRIPT_HIRAGANA,
    DECODER_SCRIPT_KATAKANA,
    DECODER_SCRIPT_BOPOMOFO,
    DECODER_SCRIPT_HAN,
    DECODER_SCRIPT_YI,
    DECODER_SCRIPT_OLD_ITALIC,
    DECODER_SCRIPT_GOTHIC,
    DECODER_SCRIPT_DESERET,
    DECODER_SCRIPT_TAGALOG,
    DECODER_SCRIPT_HANUNOO,
    DECODER_SCRIPT_BUHID,
    DECODER_SCRIPT_TAGBANWA,
    DECODER_SCRIPT_LIMBU,
    DECODER_SCRIPT_TAI_LE,
    DECODER_SCRIPT_LINEAR_B,
    DECODER_SCRIPT_UGARITIC,
    DECODER_SCRIPT_SHAVIAN,
    DECODER_SCRIPT_OSMANYA,
    DECODER_SCRIPT_CYPRIOT,
    DECODER_SCRIPT_BRAILLE,
    DECODER_SCRIPT_BUGINESE,
    DECODER_SCRIPT_COPTIC,
    DECODER_SCRIPT_NEW_TAI_LUE,
    DECODER_SCRIPT_GLAGOLITIC,
    DECODER_SCRIPT_TIFINAGH,
    DECODER_SCRIPT_SYLOTI_NAGRI,
    DECODER_SCRIPT_OLD_PERSIAN,
    DECODER_SCRIPT_KHAROSHTHI,
    DECODER_SCRIPT_BALINESE,
    DECODER_SCRIPT_CUNEIFORM,
    DECODER_SCRIPT_PHOENICIAN,
    DECODER_SCRIPT_PHAGS_PA,
    DECODER_SCRIPT_NKO,
    DECODER_SCRIPT_SUNDANESE,
    DECODER_SCRIPT_LEPCHA,
    DECODER_SCRIPT_OL_CHIKI,
    DECODER_SCRIPT_VAI,
    DECODER_SCRIPT_SAURASHTRA,
    DECODER_SCRIPT_KAYAH_LI,
    DECODER_SCRIPT_REJANG,
    DECODER_SCRIPT_LYCIAN,
    DECODER_SCRIPT_CARIAN,
    DECODER_SCRIPT_LYDIAN,
    DECODER_SCRIPT_CHAM,
    DECODER_SCRIPT_TAI_THAM,
    DECODER_SCRIPT_TAI_VIET,
    DECODER_SCRIPT_AVESTAN,
    DECODER_SCRIPT_EGYPTIAN_HIEROGLYPHS,
    DECODER_SCRIPT_SAMARITAN,
    DECODER_SCRIPT_LISU,
    DECODER_SCRIPT_BAMUM,
    DECODER_SCRIPT_JAVANESE,
    DECODER_SCRIPT_MEETEI_MAYEK,
    DECODER_SCRIPT_IMPERIAL_ARAMAIC,
    DECODER_SCRIPT_OLD_SOUTH_ARABIAN,
    DECODER_SCRIPT_INSCRIPTIONAL_PARTHIAN,
    DECODER_SCRIPT_INSCRIPTIONAL_PAHLAVI,
    DECODER_SCRIPT_OLD_TURKIC,
    DECODER_SCRIPT_KAITHI,
    DECODER_SCRIPT_BATAK,
    DECODER_SCRIPT_BRAHMI,
    DECODER_SCRIPT_MANDAIC,
    DECODER_SCRIPT_CHAKMA,
    DECODER_SCRIPT_MEROITIC_CURSIVE,
    DECODER_SCRIPT_MEROITIC_HIEROGLYPHS,
    DECODER_SCRIPT_MIAO,
    DECODER_SCRIPT_SHARADA,
    DECODER_SCRIPT_SORA_SOMPENG,
    DECODER_SCRIPT_TAKRI,
    DECODER_SCRIPT_CAUCASIAN_ALBANIAN,
    DECODER_SCRIPT_BASSA_VAH,
    DECODER_SCRIPT_DUPLOYAN,
    DECODER_SCRIPT_ELBASAN,
    DECODER_SCRIPT_GRANTHA,
    DECODER_SCRIPT_KHOJKI,
    DECODER_SCRIPT_KHUDAWADI,
    DECODER_SCRIPT_LINEAR_A,
    DECODER_SCRIPT_MAHAJANI,
    DECODER_SCRIPT_MANICHAEAN,
    DECODER_SCRIPT_MENDE_KIKAKUI,
    DECODER_SCRIPT_MODI,
    DECODER_SCRIPT_MRO,
    DECODER_SCRIPT_NABATAEAN,
    DECODER_SCRIPT_OLD_NORTH_ARABIAN,
    DECODER_SCRIPT_OLD_PERMIC,
    DECODER_SCRIPT_PAHAWH_HMONG,
    DECODER_SCRIPT_PALMYRENE,
    DECODER_SCRIPT_PAU_CIN_HAU,
    DECODER_SCRIPT_PSALTER_PAHLAVI,
    DECODER_SCRIPT_SIDDHAM,
    DECODER_SCRIPT_TIRHUTA,
    DECODER_SCRIPT_WARANG_CITI,
    DECODER_SCRIPT_AHOM,
    DECODER_SCRIPT_ANATOLIAN_HIEROGLYPHS,
    DECODER_SCRIPT_HATRAN,
    DECODER_SCRIPT_MULTANI,
    DECODER_SCRIPT_OLD_HUNGARIAN,
    DECODER_SCRIPT_SIGNWRITING,
    DECODER_SCRIPT_ADLAM,
    DECODER_SCRIPT_BHAIKSUKI,
    DECODER_SCRIPT_MARCHEN,
    DECODER_SCRIPT_NEWA,
    DECODER_SCRIPT_OSAGE,
    DECODER_SCRIPT_TANGUT,
    DECODER_SCRIPT_MASARAM_GONDI,
    DECODER_SCRIPT_NUSHU,
    DECODER_SCRIPT_SOYOMBO,
    DECODER_SCRIPT_ZANABAZAR_SQUARE,
    DECODER_SCRIPT_DOGRA,
    DECODER_SCRIPT_GUNJALA_GONDI,
    DECODER_SCRIPT_HANIFI_ROHINGYA,
    DECODER_SCRIPT_MAKASAR,
    DECODER_SCRIPT_MEDEFAIDRIN,
    DECODER_SCRIPT_OLD_SOGDIAN,
    DECODER_SCRIPT_SOGDIAN,
    DECODER_SCRIPT_ELYMAIC,
    DECODER_SCRIPT_NANDINAGARI,
    DECODER_SCRIPT_NYIAKENG_PUACHUE_HMONG,
    DECODER_SCRIPT_WANCHO,
    DECODER_SCRIPT_CHORASMIAN,
    DECODER_SCRIPT_DIVES_AKURU,
    DECODER_SCRIPT_KHITAN_SMALL_SCRIPT,
    DECODER_SCRIPT_YEZIDI,
    DECODER_SCRIPT_CYPRO_MINOAN,
    DECODER_SCRIPT_OLD_UYGHUR,
    DECODER_SCRIPT_TANGSA,
    DECODER_SCRIPT_TOTO,
    DECODER_SCRIPT_VITHKUQI,
    DECODER_SCRIPT_KATAKANA_OR_HIRAGANA,
    DECODER_SCRIPT_KAWI,
    DECODER_SCRIPT_NAG_MUNDARI,
    DECODER_SCRIPT_OL_ONAL,
    DECODER_SCRIPT_TOLONG_SIKI,
    DECODER_SCRIPT_SUNUWAR,
    DECODER_SCRIPT_TODHRI,
    DECODER_SCRIPT_GARAY,
    DECODER_SCRIPT_GURUNG_KHEMA,
    DECODER_SCRIPT_KIRAT_RAI,
    DECODER_SCRIPT_TULU_TIGALARI,
    DECODER_SCRIPT_SIDETIC,
    DECODER_SCRIPT_BERIA_ERFE,
    DECODER_SCRIPT_TAI_YO,
    DECODER_SCRIPT_JURCHEN,         /**< Unicode 18.0 */
    DECODER_SCRIPT_PROTO_CUNEIFORM, /**< Unicode 18.0 */
    DECODER_SCRIPT_SEAL,            /**< Unicode 18.0 */
    DECODER_SCRIPT_COUNT /**< Total number of scripts (sentinel, not a valid script). */
} decoder_script_t;

/**
 * @brief Broad regional/cultural grouping of writing systems.
 *
 * The taxonomy is informal: Unicode does not define "script families."
 * Choices were made on cultural-region grounds, by where a script is used,
 * not by its structure: Cherokee and Canadian Aboriginal Syllabics →
 * American, N'Ko → African, Hanifi Rohingya → South Asian, Mongolian → East
 * Asian, Tibetan → Southeast Asian (with the Brahmic scripts of the region),
 * Coptic → European (with Greek, its source). Such boundary cases are
 * debatable.
 * `COMMON` covers shared characters (digits, punctuation) and inherited
 * combining marks. `UNKNOWN` covers scripts the library has not classified.
 */
typedef enum {
    DECODER_SCRIPT_FAMILY_UNKNOWN = 0,
    DECODER_SCRIPT_FAMILY_COMMON,           /**< Common / Inherited. */
    DECODER_SCRIPT_FAMILY_AFRICAN,
    DECODER_SCRIPT_FAMILY_AMERICAN,
    DECODER_SCRIPT_FAMILY_EAST_ASIAN,
    DECODER_SCRIPT_FAMILY_EUROPEAN,
    DECODER_SCRIPT_FAMILY_MIDDLE_EASTERN,
    DECODER_SCRIPT_FAMILY_SOUTH_ASIAN,
    DECODER_SCRIPT_FAMILY_SOUTHEAST_ASIAN,
    DECODER_SCRIPT_FAMILY_SYMBOLS,          /**< Braille, SignWriting, shorthand. */
    DECODER_SCRIPT_FAMILY_COUNT
} decoder_script_family_t;

/**
 * @brief Indic_Syllabic_Category property (UAX #44).
 *
 * Sourced from `IndicSyllabicCategory.txt`. Code points outside any Indic
 * script (or unassigned) report `DECODER_INDIC_SYLLABIC_OTHER`.
 */
typedef enum {
    DECODER_INDIC_SYLLABIC_OTHER = 0,
    DECODER_INDIC_SYLLABIC_AVAGRAHA,
    DECODER_INDIC_SYLLABIC_BINDU,
    DECODER_INDIC_SYLLABIC_BRAHMI_JOINING_NUMBER,
    DECODER_INDIC_SYLLABIC_CANTILLATION_MARK,
    DECODER_INDIC_SYLLABIC_CONSONANT,
    DECODER_INDIC_SYLLABIC_CONSONANT_DEAD,
    DECODER_INDIC_SYLLABIC_CONSONANT_FINAL,
    DECODER_INDIC_SYLLABIC_CONSONANT_HEAD_LETTER,
    DECODER_INDIC_SYLLABIC_CONSONANT_INITIAL_POSTFIXED,
    DECODER_INDIC_SYLLABIC_CONSONANT_KILLER,
    DECODER_INDIC_SYLLABIC_CONSONANT_MEDIAL,
    DECODER_INDIC_SYLLABIC_CONSONANT_PLACEHOLDER,
    DECODER_INDIC_SYLLABIC_CONSONANT_PRECEDING_REPHA,
    DECODER_INDIC_SYLLABIC_CONSONANT_PREFIXED,
    DECODER_INDIC_SYLLABIC_CONSONANT_SUBJOINED,
    DECODER_INDIC_SYLLABIC_CONSONANT_SUCCEEDING_REPHA,
    DECODER_INDIC_SYLLABIC_CONSONANT_WITH_STACKER,
    DECODER_INDIC_SYLLABIC_GEMINATION_MARK,
    DECODER_INDIC_SYLLABIC_INVISIBLE_STACKER,
    DECODER_INDIC_SYLLABIC_JOINER,
    DECODER_INDIC_SYLLABIC_MODIFYING_LETTER,
    DECODER_INDIC_SYLLABIC_NON_JOINER,
    DECODER_INDIC_SYLLABIC_NUKTA,
    DECODER_INDIC_SYLLABIC_NUMBER,
    DECODER_INDIC_SYLLABIC_NUMBER_JOINER,
    DECODER_INDIC_SYLLABIC_PURE_KILLER,
    DECODER_INDIC_SYLLABIC_REGISTER_SHIFTER,
    DECODER_INDIC_SYLLABIC_REORDERING_KILLER,
    DECODER_INDIC_SYLLABIC_SYLLABLE_MODIFIER,
    DECODER_INDIC_SYLLABIC_TONE_LETTER,
    DECODER_INDIC_SYLLABIC_TONE_MARK,
    DECODER_INDIC_SYLLABIC_VIRAMA,
    DECODER_INDIC_SYLLABIC_VISARGA,
    DECODER_INDIC_SYLLABIC_VOWEL,
    DECODER_INDIC_SYLLABIC_VOWEL_DEPENDENT,
    DECODER_INDIC_SYLLABIC_VOWEL_INDEPENDENT,
    DECODER_INDIC_SYLLABIC_COUNT
} decoder_indic_syllabic_category_t;

/**
 * @brief Indic_Positional_Category property (UAX #44).
 *
 * Sourced from `IndicPositionalCategory.txt`. The default value `NA` covers
 * code points that have no positional classification (most non-Indic scripts).
 */
typedef enum {
    DECODER_INDIC_POSITIONAL_NA = 0, /**< Not_Applicable */
    DECODER_INDIC_POSITIONAL_RIGHT,
    DECODER_INDIC_POSITIONAL_LEFT,
    DECODER_INDIC_POSITIONAL_VISUAL_ORDER_LEFT,
    DECODER_INDIC_POSITIONAL_LEFT_AND_RIGHT,
    DECODER_INDIC_POSITIONAL_TOP,
    DECODER_INDIC_POSITIONAL_BOTTOM,
    DECODER_INDIC_POSITIONAL_TOP_AND_BOTTOM,
    DECODER_INDIC_POSITIONAL_TOP_AND_RIGHT,
    DECODER_INDIC_POSITIONAL_TOP_AND_LEFT,
    DECODER_INDIC_POSITIONAL_TOP_AND_LEFT_AND_RIGHT,
    DECODER_INDIC_POSITIONAL_BOTTOM_AND_RIGHT,
    DECODER_INDIC_POSITIONAL_BOTTOM_AND_LEFT,
    DECODER_INDIC_POSITIONAL_TOP_AND_BOTTOM_AND_RIGHT,
    DECODER_INDIC_POSITIONAL_TOP_AND_BOTTOM_AND_LEFT,
    DECODER_INDIC_POSITIONAL_OVERSTRUCK,
    DECODER_INDIC_POSITIONAL_COUNT
} decoder_indic_positional_category_t;

/** @brief The type of a Name_Alias (NameAliases.txt). */
typedef enum {
    DECODER_NAME_ALIAS_CORRECTION = 0,  /**< a corrected name (the formal one is wrong) */
    DECODER_NAME_ALIAS_CONTROL = 1,     /**< an ISO 6429 name of a control */
    DECODER_NAME_ALIAS_ALTERNATE = 2,   /**< a widely used alternate name */
    DECODER_NAME_ALIAS_FIGMENT = 3,     /**< documented, never in a standard */
    DECODER_NAME_ALIAS_ABBREVIATION = 4 /**< a common abbreviation */
} decoder_name_alias_type_t;

/** @brief One Name_Alias: the name (static, NUL-terminated) and its type. */
typedef struct {
    const char *alias;
    decoder_name_alias_type_t type;
} decoder_name_alias_t;

/** @brief Indic_Conjunct_Break (DerivedCoreProperties.txt; UAX #29 GB9c). */
typedef enum {
    DECODER_INCB_NONE = 0,      /**< [None] */
    DECODER_INCB_LINKER = 1,    /**< [Linker] */
    DECODER_INCB_CONSONANT = 2, /**< [Consonant] */
    DECODER_INCB_EXTEND = 3     /**< [Extend] */
} decoder_indic_conjunct_break_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Break Properties (UAX #29)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Grapheme Cluster Break property values (UAX #29, Table 2).
 *
 * [XX] is the short alias of PropertyValueAliases.txt.
 */
typedef enum {
    DECODER_GRAPHEME_OTHER = 0,          /**< Any other character. [XX] */
    DECODER_GRAPHEME_CR,                 /**< Carriage return (U+000D). [CR] */
    DECODER_GRAPHEME_LF,                 /**< Line feed (U+000A). [LF] */
    DECODER_GRAPHEME_CONTROL,            /**< Control, Cf, Zl, Zp (except ZWJ). [CN] */
    DECODER_GRAPHEME_EXTEND,             /**< Grapheme_Extend = true (Mn, Me, etc.). [EX] */
    DECODER_GRAPHEME_ZWJ,                /**< Zero Width Joiner (U+200D). [ZWJ] */
    DECODER_GRAPHEME_REGIONAL_INDICATOR, /**< Regional indicator (U+1F1E6..U+1F1FF). [RI] */
    DECODER_GRAPHEME_PREPEND,            /**< Prepend characters. [PP] */
    DECODER_GRAPHEME_SPACINGMARK,        /**< SpacingMark (Mc with specific exclusions). [SM] */
    DECODER_GRAPHEME_L,                  /**< Hangul Leading Jamo (L). [L] */
    DECODER_GRAPHEME_V,                  /**< Hangul Vowel Jamo (V). [V] */
    DECODER_GRAPHEME_T,                  /**< Hangul Trailing Jamo (T). [T] */
    DECODER_GRAPHEME_LV,                 /**< Hangul LV syllable. [LV] */
    DECODER_GRAPHEME_LVT                 /**< Hangul LVT syllable. [LVT] */
} decoder_grapheme_break_t;

/**
 * @brief Word Break property values (UAX #29, Table 3).
 */
typedef enum {
    DECODER_WORD_OTHER = 0,          /**< Any other character. [XX] */
    DECODER_WORD_CR,                 /**< Carriage return. [CR] */
    DECODER_WORD_LF,                 /**< Line feed. [LF] */
    DECODER_WORD_NEWLINE,            /**< Other line breaks (NEL, PS, LS). [NL] */
    DECODER_WORD_EXTEND,             /**< Grapheme extending characters. [Extend] */
    DECODER_WORD_ZWJ,                /**< Zero Width Joiner. [ZWJ] */
    DECODER_WORD_REGIONAL_INDICATOR, /**< Regional indicator. [RI] */
    DECODER_WORD_FORMAT,             /**< Format characters (Cf). [FO] */
    DECODER_WORD_KATAKANA,           /**< Katakana. [KA] */
    DECODER_WORD_HEBREW_LETTER,       /**< Hebrew letter. [HL] */
    DECODER_WORD_ALETTER,            /**< Alphabetic letter. [LE] */
    DECODER_WORD_SINGLE_QUOTE,        /**< Single quote (U+0027). [SQ] */
    DECODER_WORD_DOUBLE_QUOTE,        /**< Double quote (U+0022). [DQ] */
    DECODER_WORD_MIDNUMLET,          /**< Mid-number-letter (e.g. full stop). [MB] */
    DECODER_WORD_MIDLETTER,          /**< Mid-letter (e.g. colon). [ML] */
    DECODER_WORD_MIDNUM,             /**< Mid-number (e.g. comma). [MN] */
    DECODER_WORD_NUMERIC,            /**< Numeric. [NU] */
    DECODER_WORD_EXTENDNUMLET,       /**< Extend-number-letter (underscore, etc.). [EX] */
    DECODER_WORD_WSEGSPACE           /**< Whitespace for word segmentation. [WSegSpace] */
} decoder_word_break_t;

/**
 * @brief Sentence Break property values (UAX #29, Table 4).
 */
typedef enum {
    DECODER_SENTENCE_OTHER = 0, /**< Any other character. [XX] */
    DECODER_SENTENCE_CR,        /**< Carriage return. [CR] */
    DECODER_SENTENCE_LF,        /**< Line feed. [LF] */
    DECODER_SENTENCE_EXTEND,    /**< Grapheme extend. [EX] */
    DECODER_SENTENCE_SEP,       /**< Separator (line/paragraph). [SE] */
    DECODER_SENTENCE_FORMAT,    /**< Format character. [FO]  */
    DECODER_SENTENCE_SP,        /**< Whitespace. [SP] */
    DECODER_SENTENCE_LOWER,     /**< Lowercase letter. [LO] */
    DECODER_SENTENCE_UPPER,     /**< Uppercase letter. [UP] */
    DECODER_SENTENCE_OLETTER,   /**< Other letter. [LE] */
    DECODER_SENTENCE_NUMERIC,   /**< Numeric. [NU] */
    DECODER_SENTENCE_ATERM,     /**< Sentence-ending period (.). [AT] */
    DECODER_SENTENCE_SCONTINUE, /**< Sentence continuation (;). [SC] */
    DECODER_SENTENCE_STERM,     /**< Sentence terminal (! ?). [ST] */
    DECODER_SENTENCE_CLOSE      /**< Close punctuation. [CL] */
} decoder_sentence_break_t;

/**
 * @brief Line_Break property values (UAX #14, LineBreak.txt), as the file
 * assigns them (before LB1 resolves AI, SA, CJ, ...). [XX] is the short
 * alias of PropertyValueAliases.txt.
 */
typedef enum {
    DECODER_LB_XX = 0,       /**< Unknown [XX] */
    DECODER_LB_OP = 1,       /**< Open_Punctuation [OP] */
    DECODER_LB_CL = 2,       /**< Close_Punctuation [CL] */
    DECODER_LB_CP = 3,       /**< Close_Parenthesis [CP] */
    DECODER_LB_QU = 4,       /**< Quotation [QU] */
    DECODER_LB_GL = 5,       /**< Glue [GL] */
    DECODER_LB_NS = 6,       /**< Nonstarter [NS] */
    DECODER_LB_EX = 7,       /**< Exclamation [EX] */
    DECODER_LB_SY = 8,       /**< Break_Symbols [SY] */
    DECODER_LB_IS = 9,       /**< Infix_Numeric [IS] */
    DECODER_LB_PR = 10,      /**< Prefix_Numeric [PR] */
    DECODER_LB_PO = 11,      /**< Postfix_Numeric [PO] */
    DECODER_LB_NU = 12,      /**< Numeric [NU] */
    DECODER_LB_AL = 13,      /**< Alphabetic [AL] */
    DECODER_LB_HL = 14,      /**< Hebrew_Letter [HL] */
    DECODER_LB_ID = 15,      /**< Ideographic [ID] */
    DECODER_LB_IN = 16,      /**< Inseparable [IN] */
    DECODER_LB_HY = 17,      /**< Hyphen [HY] */
    DECODER_LB_BA = 18,      /**< Break_After [BA] */
    DECODER_LB_BB = 19,      /**< Break_Before [BB] */
    DECODER_LB_B2 = 20,      /**< Break_Both [B2] */
    DECODER_LB_ZW = 21,      /**< ZWSpace [ZW] */
    DECODER_LB_CM = 22,      /**< Combining_Mark [CM] */
    DECODER_LB_WJ = 23,      /**< Word_Joiner [WJ] */
    DECODER_LB_H2 = 24,      /**< H2 [H2] */
    DECODER_LB_H3 = 25,      /**< H3 [H3] */
    DECODER_LB_JL = 26,      /**< JL [JL] */
    DECODER_LB_JV = 27,      /**< JV [JV] */
    DECODER_LB_JT = 28,      /**< JT [JT] */
    DECODER_LB_RI = 29,      /**< Regional_Indicator [RI] */
    DECODER_LB_EB = 30,      /**< E_Base [EB] */
    DECODER_LB_EM = 31,      /**< E_Modifier [EM] */
    DECODER_LB_ZWJ = 32,     /**< ZWJ [ZWJ] */
    DECODER_LB_CB = 33,      /**< Contingent_Break [CB] */
    DECODER_LB_AI = 34,      /**< Ambiguous [AI] */
    DECODER_LB_BK = 35,      /**< Mandatory_Break [BK] */
    DECODER_LB_CR = 36,      /**< Carriage_Return [CR] */
    DECODER_LB_LF = 37,      /**< Line_Feed [LF] */
    DECODER_LB_NL = 38,      /**< Next_Line [NL] */
    DECODER_LB_SA = 39,      /**< Complex_Context [SA] */
    DECODER_LB_SG = 40,      /**< Surrogate [SG] */
    DECODER_LB_SP = 41,      /**< Space [SP] */
    DECODER_LB_CJ = 42,      /**< Conditional_Japanese_Starter [CJ] */
    DECODER_LB_HH = 43,      /**< Unambiguous_Hyphen [HH] */
    DECODER_LB_AK = 44,      /**< Aksara [AK] */
    DECODER_LB_AP = 45,      /**< Aksara_Prebase [AP] */
    DECODER_LB_AS = 46,      /**< Aksara_Start [AS] */
    DECODER_LB_VF = 47,      /**< Virama_Final [VF] */
    DECODER_LB_VI = 48,      /**< Virama [VI] */
    DECODER_LB_COUNT
} decoder_line_break_class_t;

/**
 * @brief Hangul_Syllable_Type property values (HangulSyllableType.txt).
 */
typedef enum {
    DECODER_HST_NA = 0, /**< Not_Applicable [NA] */
    DECODER_HST_L,      /**< Leading_Jamo [L] */
    DECODER_HST_V,      /**< Vowel_Jamo [V] */
    DECODER_HST_T,      /**< Trailing_Jamo [T] */
    DECODER_HST_LV,     /**< LV_Syllable [LV] */
    DECODER_HST_LVT     /**< LVT_Syllable [LVT] */
} decoder_hangul_syllable_type_t;

/**
 * @brief Joining_Type property values (ArabicShaping.txt, UAX #44 derivation).
 */
typedef enum {
    DECODER_JT_U = 0, /**< Non_Joining [U] */
    DECODER_JT_C,     /**< Join_Causing [C] */
    DECODER_JT_D,     /**< Dual_Joining [D] */
    DECODER_JT_R,     /**< Right_Joining [R] */
    DECODER_JT_L,     /**< Left_Joining [L] */
    DECODER_JT_T      /**< Transparent [T] */
} decoder_joining_type_t;

/**
 * @brief Decomposition_Type property values (UnicodeData.txt field 5 tags).
 */
typedef enum {
    DECODER_DT_NONE = 0,  /**< None [None] */
    DECODER_DT_CANONICAL, /**< Canonical [Can] */
    DECODER_DT_COMPAT,    /**< Compat [Com] */
    DECODER_DT_CIRCLE,    /**< Circle [Enc] */
    DECODER_DT_FINAL,     /**< Final [Fin] */
    DECODER_DT_FONT,      /**< Font [Font] */
    DECODER_DT_FRACTION,  /**< Fraction [Fra] */
    DECODER_DT_INITIAL,   /**< Initial [Init] */
    DECODER_DT_ISOLATED,  /**< Isolated [Iso] */
    DECODER_DT_MEDIAL,    /**< Medial [Med] */
    DECODER_DT_NARROW,    /**< Narrow [Nar] */
    DECODER_DT_NOBREAK,   /**< Nobreak [Nb] */
    DECODER_DT_SMALL,     /**< Small [Sml] */
    DECODER_DT_SQUARE,    /**< Square [Sqr] */
    DECODER_DT_SUB,       /**< Sub [Sub] */
    DECODER_DT_SUPER,     /**< Super [Sup] */
    DECODER_DT_VERTICAL,  /**< Vertical [Vert] */
    DECODER_DT_WIDE       /**< Wide [Wide] */
} decoder_decomposition_type_t;

/**
 * @brief Joining_Group property values (ArabicShaping.txt field 3).
 * [Name] is the alias of PropertyValueAliases.txt.
 */
typedef enum {
    DECODER_JG_NO_JOINING_GROUP = 0, /**< [No_Joining_Group] */
    DECODER_JG_AFRICAN_FEH, /**< [African_Feh] */
    DECODER_JG_AFRICAN_NOON, /**< [African_Noon] */
    DECODER_JG_AFRICAN_QAF, /**< [African_Qaf] */
    DECODER_JG_AIN, /**< [Ain] */
    DECODER_JG_ALAPH, /**< [Alaph] */
    DECODER_JG_ALEF, /**< [Alef] */
    DECODER_JG_BEH, /**< [Beh] */
    DECODER_JG_BETH, /**< [Beth] */
    DECODER_JG_BURUSHASKI_YEH_BARREE, /**< [Burushaski_Yeh_Barree] */
    DECODER_JG_CROWN_AIN, /**< [Crown_Ain] */
    DECODER_JG_CROWN_BEH, /**< [Crown_Beh] */
    DECODER_JG_CROWN_FEH, /**< [Crown_Feh] */
    DECODER_JG_CROWN_HAH, /**< [Crown_Hah] */
    DECODER_JG_CROWN_HEH, /**< [Crown_Heh] */
    DECODER_JG_CROWN_KAF, /**< [Crown_Kaf] */
    DECODER_JG_CROWN_MEEM, /**< [Crown_Meem] */
    DECODER_JG_CROWN_SAD, /**< [Crown_Sad] */
    DECODER_JG_CROWN_SEEN, /**< [Crown_Seen] */
    DECODER_JG_CROWN_TAH, /**< [Crown_Tah] */
    DECODER_JG_DAL, /**< [Dal] */
    DECODER_JG_DALATH_RISH, /**< [Dalath_Rish] */
    DECODER_JG_E, /**< [E] */
    DECODER_JG_FARSI_YEH, /**< [Farsi_Yeh] */
    DECODER_JG_FE, /**< [Fe] */
    DECODER_JG_FEH, /**< [Feh] */
    DECODER_JG_FINAL_SEMKATH, /**< [Final_Semkath] */
    DECODER_JG_GAF, /**< [Gaf] */
    DECODER_JG_GAMAL, /**< [Gamal] */
    DECODER_JG_HAH, /**< [Hah] */
    DECODER_JG_HANIFI_ROHINGYA_KINNA_YA, /**< [Hanifi_Rohingya_Kinna_Ya] */
    DECODER_JG_HANIFI_ROHINGYA_PA, /**< [Hanifi_Rohingya_Pa] */
    DECODER_JG_HE, /**< [He] */
    DECODER_JG_HEH, /**< [Heh] */
    DECODER_JG_HEH_GOAL, /**< [Heh_Goal] */
    DECODER_JG_HETH, /**< [Heth] */
    DECODER_JG_KAF, /**< [Kaf] */
    DECODER_JG_KAPH, /**< [Kaph] */
    DECODER_JG_KASHMIRI_YEH, /**< [Kashmiri_Yeh] */
    DECODER_JG_KHAPH, /**< [Khaph] */
    DECODER_JG_KNOTTED_HEH, /**< [Knotted_Heh] */
    DECODER_JG_LAM, /**< [Lam] */
    DECODER_JG_LAMADH, /**< [Lamadh] */
    DECODER_JG_MALAYALAM_BHA, /**< [Malayalam_Bha] */
    DECODER_JG_MALAYALAM_JA, /**< [Malayalam_Ja] */
    DECODER_JG_MALAYALAM_LLA, /**< [Malayalam_Lla] */
    DECODER_JG_MALAYALAM_LLLA, /**< [Malayalam_Llla] */
    DECODER_JG_MALAYALAM_NGA, /**< [Malayalam_Nga] */
    DECODER_JG_MALAYALAM_NNA, /**< [Malayalam_Nna] */
    DECODER_JG_MALAYALAM_NNNA, /**< [Malayalam_Nnna] */
    DECODER_JG_MALAYALAM_NYA, /**< [Malayalam_Nya] */
    DECODER_JG_MALAYALAM_RA, /**< [Malayalam_Ra] */
    DECODER_JG_MALAYALAM_SSA, /**< [Malayalam_Ssa] */
    DECODER_JG_MALAYALAM_TTA, /**< [Malayalam_Tta] */
    DECODER_JG_MANICHAEAN_ALEPH, /**< [Manichaean_Aleph] */
    DECODER_JG_MANICHAEAN_AYIN, /**< [Manichaean_Ayin] */
    DECODER_JG_MANICHAEAN_BETH, /**< [Manichaean_Beth] */
    DECODER_JG_MANICHAEAN_DALETH, /**< [Manichaean_Daleth] */
    DECODER_JG_MANICHAEAN_DHAMEDH, /**< [Manichaean_Dhamedh] */
    DECODER_JG_MANICHAEAN_FIVE, /**< [Manichaean_Five] */
    DECODER_JG_MANICHAEAN_GIMEL, /**< [Manichaean_Gimel] */
    DECODER_JG_MANICHAEAN_HETH, /**< [Manichaean_Heth] */
    DECODER_JG_MANICHAEAN_HUNDRED, /**< [Manichaean_Hundred] */
    DECODER_JG_MANICHAEAN_KAPH, /**< [Manichaean_Kaph] */
    DECODER_JG_MANICHAEAN_LAMEDH, /**< [Manichaean_Lamedh] */
    DECODER_JG_MANICHAEAN_MEM, /**< [Manichaean_Mem] */
    DECODER_JG_MANICHAEAN_NUN, /**< [Manichaean_Nun] */
    DECODER_JG_MANICHAEAN_ONE, /**< [Manichaean_One] */
    DECODER_JG_MANICHAEAN_PE, /**< [Manichaean_Pe] */
    DECODER_JG_MANICHAEAN_QOPH, /**< [Manichaean_Qoph] */
    DECODER_JG_MANICHAEAN_RESH, /**< [Manichaean_Resh] */
    DECODER_JG_MANICHAEAN_SADHE, /**< [Manichaean_Sadhe] */
    DECODER_JG_MANICHAEAN_SAMEKH, /**< [Manichaean_Samekh] */
    DECODER_JG_MANICHAEAN_TAW, /**< [Manichaean_Taw] */
    DECODER_JG_MANICHAEAN_TEN, /**< [Manichaean_Ten] */
    DECODER_JG_MANICHAEAN_TETH, /**< [Manichaean_Teth] */
    DECODER_JG_MANICHAEAN_THAMEDH, /**< [Manichaean_Thamedh] */
    DECODER_JG_MANICHAEAN_TWENTY, /**< [Manichaean_Twenty] */
    DECODER_JG_MANICHAEAN_WAW, /**< [Manichaean_Waw] */
    DECODER_JG_MANICHAEAN_YODH, /**< [Manichaean_Yodh] */
    DECODER_JG_MANICHAEAN_ZAYIN, /**< [Manichaean_Zayin] */
    DECODER_JG_MEEM, /**< [Meem] */
    DECODER_JG_MIM, /**< [Mim] */
    DECODER_JG_NOON, /**< [Noon] */
    DECODER_JG_NUN, /**< [Nun] */
    DECODER_JG_NYA, /**< [Nya] */
    DECODER_JG_PE, /**< [Pe] */
    DECODER_JG_QAF, /**< [Qaf] */
    DECODER_JG_QAPH, /**< [Qaph] */
    DECODER_JG_REH, /**< [Reh] */
    DECODER_JG_REVERSED_PE, /**< [Reversed_Pe] */
    DECODER_JG_ROHINGYA_YEH, /**< [Rohingya_Yeh] */
    DECODER_JG_SAD, /**< [Sad] */
    DECODER_JG_SADHE, /**< [Sadhe] */
    DECODER_JG_SEEN, /**< [Seen] */
    DECODER_JG_SEMKATH, /**< [Semkath] */
    DECODER_JG_SHIN, /**< [Shin] */
    DECODER_JG_STRAIGHT_WAW, /**< [Straight_Waw] */
    DECODER_JG_SWASH_KAF, /**< [Swash_Kaf] */
    DECODER_JG_SYRIAC_WAW, /**< [Syriac_Waw] */
    DECODER_JG_TAH, /**< [Tah] */
    DECODER_JG_TAW, /**< [Taw] */
    DECODER_JG_TEH_MARBUTA, /**< [Teh_Marbuta] */
    DECODER_JG_TEH_MARBUTA_GOAL, /**< [Teh_Marbuta_Goal] */
    DECODER_JG_TETH, /**< [Teth] */
    DECODER_JG_THIN_NOON, /**< [Thin_Noon] */
    DECODER_JG_THIN_YEH, /**< [Thin_Yeh] */
    DECODER_JG_VERTICAL_TAIL, /**< [Vertical_Tail] */
    DECODER_JG_WAW, /**< [Waw] */
    DECODER_JG_YEH, /**< [Yeh] */
    DECODER_JG_YEH_BARREE, /**< [Yeh_Barree] */
    DECODER_JG_YEH_WITH_TAIL, /**< [Yeh_With_Tail] */
    DECODER_JG_YUDH, /**< [Yudh] */
    DECODER_JG_YUDH_HE, /**< [Yudh_He] */
    DECODER_JG_ZAIN, /**< [Zain] */
    DECODER_JG_ZHAIN, /**< [Zhain] */
    DECODER_JG_COUNT
} decoder_joining_group_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Security Types (UTS #39)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief How two strings are confusable (UTS #39 §4): their skeletons are
 *        equal, and their resolved script sets (§5.1) meet or not.
 */
typedef enum {
    DECODER_CONFUSABLE_NONE = 0,      /**< the skeletons differ */
    DECODER_CONFUSABLE_SINGLE_SCRIPT, /**< the resolved script sets have a script in common */
    DECODER_CONFUSABLE_MIXED_SCRIPT,  /**< they have none, and one string is not single-script */
    DECODER_CONFUSABLE_WHOLE_SCRIPT   /**< they have none, and both strings are single-script
                                           (whole-script confusables are mixed-script ones too) */
} decoder_confusable_type_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Data Structures
 * ═══════════════════════════════════════════════════════════════════════════ */

/** @brief Block identifier (opaque 16-bit value). */
typedef uint16_t decoder_block_t;

/**
 * @brief Locale descriptor for locale-sensitive operations.
 *
 * Pass to functions like decoder_string_to_upper_locale() to enable
 * language-specific case mappings. Current tailorings cover Turkic dotted and
 * dotless I rules; unsupported locale tags fall back to default Unicode
 * mappings.
 * Any field may be NULL to use the default.
 */
typedef struct {
    const char *language; /**< ISO 639-1 language code (e.g. "tr", "lt"). */
    const char *country;  /**< ISO 3166-1 country code (e.g. "TR"). */
    const char *variant;  /**< Optional variant subtag. */
    const char *encoding; /**< Optional encoding name (e.g. "UTF-8"). */
} decoder_locale_t;

/**
 * @brief Result of a multi-script analysis.
 *
 * Returned by decoder_analyze_scripts(). The scripts array is heap-allocated
 * and must be freed with decoder_script_analysis_free().
 */
typedef struct {
    decoder_script_t *scripts; /**< Array of distinct scripts found. */
    size_t count;              /**< Number of distinct scripts. */
    bool has_common;           /**< Whether DECODER_SCRIPT_COMMON was found. */
    bool has_inherited;        /**< Whether DECODER_SCRIPT_INHERITED was found. */
    bool is_mixed_script;      /**< More than one Script run (decoder_is_mixed_script():
                                    UAX #24; Han + Hiragana counts, so does Unknown). */
} decoder_script_analysis_t;

/**
 * @brief Represents a contiguous run of characters belonging to the same script.
 * 
 * Used by decoder_detect_script_runs() to segment text into script blocks
 * following UAX #24 rules for Common and Inherited characters.
 */
typedef struct {
    size_t start;             /**< Start index (inclusive). */
    size_t end;               /**< End index (exclusive). */
    decoder_script_t script;  /**< Script of this run. */
} decoder_script_run_t;

/**
 * @brief Result of a homoglyph lookup.
 *
 * Returned by decoder_find_homoglyphs(). The homoglyphs array is
 * heap-allocated and must be freed with decoder_homoglyph_result_free().
 */
typedef struct {
    uint32_t *homoglyphs; /**< Array of homoglyph code points. */
    size_t count;         /**< Number of homoglyphs found. */
} decoder_homoglyph_result_t;

/**
 * @brief A text segment defined by its start and end positions.
 *
 * Used by segmentation iterators to report grapheme cluster, word,
 * or sentence boundaries. The range is [start, end) — start is
 * inclusive and end is exclusive.
 */
typedef struct {
    size_t start; /**< Start position (inclusive). */
    size_t end;   /**< End position (exclusive). */
} decoder_segment_t;

/**
 * @brief A dictionary word for optional line break tailoring.
 *
 * The word is a UTF-32 code point slice owned by the caller. The slice must
 * remain valid for the duration of the line break call that uses it.
 */
typedef struct {
    const uint32_t *codepoints; /**< Word code points. */
    size_t length;              /**< Number of code points in the word. */
} decoder_line_break_dictionary_word_t;

/**
 * @brief Callback used by optional hyphenation line break tailoring.
 *
 * The callback receives the original UTF-32 text and a candidate break
 * position. Return true to add a discretionary hyphenation break at pos.
 */
typedef bool (*decoder_line_break_hyphenation_fn)(const uint32_t *text, size_t len, size_t pos,
                                                  void *user_data);

/**
 * @brief Optional tailoring controls for UAX #14 line break APIs.
 *
 * The default value returned by decoder_line_break_default_options() keeps the
 * exact default UAX #14 behavior used by the official LineBreakTest runner.
 * Set dictionary_breaks to true to enable Decoder's built-in dictionary-based
 * opportunities for supported complex-context scripts and caller-supplied
 * dictionary words within those script runs. Set hyphenation_breaks and
 * hyphenation_callback to add
 * language-specific discretionary hyphenation opportunities.
 */
typedef struct {
    bool dictionary_breaks; /**< Enable supported dictionary line break tailoring. */
    bool hyphenation_breaks; /**< Enable callback-driven hyphenation tailoring. */
    const decoder_line_break_dictionary_word_t
        *dictionary_words; /**< Optional caller-supplied dictionary words. */
    size_t dictionary_word_count; /**< Number of caller-supplied dictionary words. */
    decoder_line_break_hyphenation_fn
        hyphenation_callback; /**< Optional callback for hyphenation candidates. */
    void *user_data; /**< Caller data passed to hyphenation_callback. */
} decoder_line_break_options_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Iterator State Structures
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Grapheme cluster iterator state.
 *
 * Initialize with decoder_grapheme_iter_init(), advance with
 * decoder_grapheme_iter_next().
 */
typedef struct {
    const uint32_t *text; /**< Pointer to the text being iterated. */
    size_t len;           /**< Length of the text. */
    size_t pos;           /**< Current position. */
} decoder_grapheme_iter_t;

/**
 * @brief Word iterator state.
 *
 * Initialize with decoder_word_iter_init(), advance with
 * decoder_word_iter_next().
 */
typedef struct {
    const uint32_t *text; /**< Pointer to the text being iterated. */
    size_t len;           /**< Length of the text. */
    size_t pos;           /**< Current position. */
} decoder_word_iter_t;

/**
 * @brief Line break iterator state (UAX #14).
 *
 * Caller-owned. decoder_line_break_iter_init() classifies the whole text once
 * (one allocation of a few bytes per code point), then each
 * decoder_line_break_iter_next() is amortized O(1): a loop over every break
 * opportunity is linear in the text. Release with decoder_line_break_iter_free().
 */
typedef struct {
    const uint32_t *_text;  /**< @private Text being iterated. */
    size_t _len;            /**< @private Its length. */
    size_t _pos;            /**< @private Last opportunity returned (0 before the first). */
    void *_items;           /**< @private Classified text. */
    bool *_tailored;        /**< @private Dictionary / hyphenation breaks, or NULL. */
} decoder_line_break_iter_t;

/**
 * @brief Sentence iterator state.
 *
 * Initialize with decoder_sentence_iter_init(), advance with
 * decoder_sentence_iter_next().
 */
typedef struct {
    const uint32_t *text; /**< Pointer to the text being iterated. */
    size_t len;           /**< Length of the text. */
    size_t pos;           /**< Current position. */
} decoder_sentence_iter_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Emoji Types (UTS #51)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Emoji skin tone modifier values.
 */
typedef enum {
    DECODER_SKIN_TONE_NONE = 0,
    DECODER_SKIN_TONE_LIGHT = 1,        /**< U+1F3FB Fitzpatrick Type-1-2 */
    DECODER_SKIN_TONE_MEDIUM_LIGHT = 2, /**< U+1F3FC Fitzpatrick Type-3   */
    DECODER_SKIN_TONE_MEDIUM = 3,       /**< U+1F3FD Fitzpatrick Type-4   */
    DECODER_SKIN_TONE_MEDIUM_DARK = 4,  /**< U+1F3FE Fitzpatrick Type-5   */
    DECODER_SKIN_TONE_DARK = 5          /**< U+1F3FF Fitzpatrick Type-6   */
} decoder_emoji_skin_tone_t;

/**
 * @brief Emoji sequence types.
 */
typedef enum {
    DECODER_EMOJI_SEQ_BASIC = 0,    /**< Single emoji codepoint.        */
    DECODER_EMOJI_SEQ_MODIFIER = 1, /**< Emoji + skin tone modifier.    */
    DECODER_EMOJI_SEQ_ZWJ = 2,      /**< Zero-width joiner sequence.    */
    DECODER_EMOJI_SEQ_FLAG = 3,     /**< Regional indicator pair.       */
    DECODER_EMOJI_SEQ_KEYCAP = 4,   /**< Keycap sequence.               */
    DECODER_EMOJI_SEQ_TAG = 5       /**< Tag-based flag sequence.       */
} decoder_emoji_sequence_type_t;

/**
 * @brief Information about a parsed emoji sequence.
 */
typedef struct {
    decoder_emoji_sequence_type_t type;  /**< Type of the sequence.                  */
    size_t length;                       /**< Length in code points.                  */
    uint32_t base_emoji;                 /**< The base emoji code point.             */
    decoder_emoji_skin_tone_t skin_tone; /**< Skin tone of the last modifier (NONE if
                                              none): one tone even when a multi-person
                                              sequence has several. */
    bool has_variation_selector;         /**< true if VS15/VS16 is present.          */
    bool has_zwj;                        /**< true if sequence contains ZWJ.         */
} decoder_emoji_sequence_info_t;

/** @brief RGI_Emoji_Qualification: the status emoji-test.txt gives a sequence. */
typedef enum {
    DECODER_EMOJI_QUALIFICATION_NONE = 0,  /**< not in emoji-test.txt */
    DECODER_EMOJI_STANDALONE_COMPONENT = 1, /**< component: a skin tone or hair component alone */
    DECODER_EMOJI_FULLY_QUALIFIED = 2,     /**< FQE (ED-18): the RGI form */
    DECODER_EMOJI_MINIMALLY_QUALIFIED = 3, /**< MQE (ED-18a): first character qualified, a U+FE0F missing */
    DECODER_EMOJI_UNQUALIFIED = 4          /**< UQE (ED-19) */
} decoder_emoji_qualification_t;

/* ═══════════════════════════════════════════════════════════════════════════
 *  Boundary Statistics (UAX #29)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Comprehensive text segmentation statistics.
 */
typedef struct {
    size_t total_code_points;       /**< Total number of code points.         */
    size_t grapheme_count;    /**< Number of grapheme clusters.         */
    size_t word_count;        /**< Number of words.                     */
    size_t sentence_count;    /**< Number of sentences.                 */
    size_t whitespace_count;  /**< Number of whitespace code points.    */
    size_t punctuation_count; /**< Number of punctuation code points.   */
} decoder_boundary_stats_t;

#ifdef __cplusplus
}
#endif

#endif /* DECODER_TYPES_H */
