// Included by compute_tests.cpp after compute/nc_words.h, inside its anonymous namespace.
void ncWords()
{
    constexpr auto ax = c::Controller::AxiomaControl;
    constexpr auto si = c::Controller::Sinumerik840Dsl;
    const auto adjacent = c::parseNcWords(" \tN+0009G00 X+.125Z-0.\tF.125 ", ax);
    check(!adjacent.invalid && adjacent.motion() && !adjacent.toolChange(ax) &&
          adjacent.word('N') == 9. && adjacent.word('X') == .125 && adjacent.word('F') == .125 &&
          adjacent.word('Z') && std::signbit(*adjacent.word('Z')) && adjacent.scalarCount() == 4,
          "ASCII adjacency, signs, decimal dot, negative zero and fixed grammar");
    check(!adjacent.word('g') && !adjacent.word('[') && !adjacent.word('G') && adjacent.hasG(0),
          "only finite scalar words are stored by key; G has its own ordered list");
    check(!c::parseNcWords("N10 G21 G18 G90 G97 G40 G49 G80 G54", ax).invalid &&
          !c::parseNcWords("N10 G710 G18 G90 G97 G40 G54", si).invalid,
          "different preparation groups for AxiOMA and SINUMERIK");
    check(c::parseNcWords("N10 G710", ax).invalid && c::parseNcWords("N10 G21", si).invalid,
          "other controller's unit selection does not fall through");
    check(c::parseNcWords("N10 T2D1M66", ax).toolChange(ax) &&
          !c::parseNcWords("N10 T2D1M66", ax).invalid &&
          !c::parseNcWords("N10 T2D1", si).invalid && c::parseNcWords("N10 T2D1", si).toolChange(si),
          "selected manual AxiOMA M66 vs SINUMERIK tool name words");
    check(c::parseNcWords("N10 T2D1M6", ax).invalid && c::parseNcWords("N10 M66", si).invalid,
          "unsupported automatic cycle or foreign manual command is not substituted");
    check(!c::parseNcWords("N10 M8", ax).invalid && !c::parseNcWords("N10 M9", si).invalid,
          "standalone coolant frames");
    for (const auto* bad : {"N10 M8 M9","N10 G18M8","N10 M9X2","N10 G0G1X1","N10 G94G95",
                            "N10 G43G49","N10 G0G80","N10 G0M66","N10 G1M30"})
        check(c::parseNcWords(bad, ax).invalid, "reject a conflicting block without dropping N");
    check(c::parseNcWords("N10 G94 G97", si).invalid && !c::parseNcWords("N10 G94 G97", ax).invalid,
          "spindle/feed group conflict applies to SINUMERIK only");
    check(c::parseNcWords("N10 T2D1G1X10", si).invalid, "tool changes cannot share a movement block");
    check(c::parseNcWords("N10G1.5", ax).invalid && c::parseNcWords("N10M-.5", ax).invalid,
          "mode words must be integral even though lexically complete decimals");
    const auto repeated = c::parseNcWords("N4N5 G0G0 M8M8X1X2", ax);
    check(repeated.invalid && repeated.word('N') == 5. && repeated.word('X') == 2. &&
          repeated.g == std::vector<int>{0,0} && repeated.m == std::vector<int>{8,8},
          "duplicates reject the block but retain last scalar and command order");
    const auto afterJunk = c::parseNcWords("G1,N2!\tX7.5.3 Z-.001", si);
    check(afterJunk.invalid && afterJunk.word('N') == 2. && afterJunk.word('X') == 7.5 &&
          afterJunk.word('Z') == -.001 && afterJunk.g == std::vector<int>{1},
          "malformed gaps and first token still retain parseable N and words");
    const auto unsupported = c::parseNcWords("$N3 G-1 M6 E2", ax);
    check(unsupported.invalid && unsupported.word('N') == 3. && !unsupported.word('E') &&
          unsupported.g == std::vector<int>{-1} && unsupported.m == std::vector<int>{6},
          "unknown scalar ignored and unknown integer commands retained in rejected block");
    check(c::parseNcWords("N10 X1E3", si).invalid && c::parseNcWords("N10 X1E3", si).word('X') == 1.,
          "exponent syntax is not accepted, not even when finite");
    for (const auto* bad : {"", "  \t", "N11 X+.", "N11 X+", "N11 XNaN", "N11 X1,4", "N11 X1\v", "n12 g0"})
        check(c::parseNcWords(bad, ax).invalid, "reject empty, malformed, non-ASCII-space and nonnormalized input");
    const auto overflow = c::parseNcWords(std::string("N9 X")+std::string(500,'9')+" X.5", si);
    check(overflow.invalid && overflow.word('N') == 9. && overflow.word('X') == .5,
          "finite words retain their values after a rejected overflow");
    const auto underflow = c::parseNcWords(std::string("N9 X0.")+std::string(500,'0')+"1", si);
    check(underflow.invalid && !underflow.word('X'), "underflowing nonzero decimal is not converted to an accepted zero");
    check(c::ncInteger(2147483647.) && c::ncInteger(-2147483647.) &&
          !c::ncInteger(-2147483648.) && !c::ncInteger(1.25) &&
          !c::ncInteger(std::numeric_limits<double>::infinity()), "existing signed exact-integer bounds");
    check(!c::parseNcWords("N-1", ax).invalid && c::parseNcWords("N-1", ax).word('N') == -1.,
          "lexical stage preserves numerically formed N; ordering/negative checks belong to the wrapper");
}
