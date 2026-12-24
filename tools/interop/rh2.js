// ZOSCII Rolling Hash 2 - reference implementation (32-bit and 64-bit variants).
// MIT License.
// ES5 only.

var g_arrSteps32 = [1, 3, 5, 7];
var g_arrSteps64 = [1, 3, 5, 7, 13, 17, 19, 23];

// ---------------------------------------------------------------- private

function roll(intValue_a)
{
	// rotate one bit left within a byte
	return ((intValue_a << 1) | (intValue_a >> 7)) & 255;
}

function stepsFor(intBits_a)
{
	var arrResult = null;

	if (intBits_a === 32)
	{
		arrResult = g_arrSteps32;
	}
	else if (intBits_a === 64)
	{
		arrResult = g_arrSteps64;
	}
	else
	{
		throw new Error('Rolling Hash 2 has a 32-bit and a 64-bit variant; asked for ' + intBits_a);
	}

	return arrResult;
}

// ---------------------------------------------------------------- public

function bytes(byPayload_a, intBits_a, blnForward_a)
{
	// One pass. Every byte enters every stride. A stride takes its turn every <step> bytes of the walk.
	var arrSteps = stepsFor(intBits_a);
	var byHash = Buffer.alloc(arrSteps.length);
	var arrCount = [];
	var intLength = byPayload_a.length;
	var intByte = 0;
	var intX = 0;
	var intK = 0;
	var intW = 0;

	while (intK < arrSteps.length)
	{
		byHash[intK] = arrSteps[intK];		// each stride starts from its own step
		arrCount.push(1);					// a stride's first turn is the second byte of the walk
		intK += 1;
	}

	while (intW < intLength)
	{
		if (blnForward_a)
		{
			intByte = byPayload_a[intW];
		}
		else
		{
			intByte = byPayload_a[intLength - 1 - intW];
		}

		intK = 0;
		while (intK < arrSteps.length)
		{
			intX = roll(byHash[intK]);

			if (intK > 0)
			{
				if (arrCount[intK] === 0)
				{
					// the stride's turn: one more roll, and the stride before it is folded in
					intX = roll(intX) ^ byHash[intK - 1];
					arrCount[intK] = arrSteps[intK];
				}
				arrCount[intK] -= 1;
			}

			intX = (intX + intByte) & 255;
			byHash[intK] = intX ^ (intX >> 3);
			intK += 1;
		}

		intW += 1;
	}

	return byHash;
}

function verify(byPayload_a, byHash_a, intBits_a, blnForward_a)
{
	return bytes(byPayload_a, intBits_a, blnForward_a).equals(byHash_a);
}

module.exports = { bytes: bytes, verify: verify };
