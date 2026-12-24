// Two-layer ZOSCII channel: microBRICS2 (inner) under BRICS2 (outer), one key file per layer,
// both key files ridden on the digits of pi, one digit along per swap.
// BRICS layer: UNINTELLIGENCE SOFTWARE LICENSE v2.0. ZOSCII: MIT.
// ES5 only.

var fs = require('fs');
var path = require('path');

var g_strPi = JSON.parse(fs.readFileSync(path.join(__dirname, 'pi.json'), 'utf8')).digits;
var g_intRideDigits = 4;			// the ride reads this many digits of pi as one number
var g_intPadMin = 10;				// prefix / suffix length, 10 or greater
var g_intPositionMin = 10;			// encoder-only: position range
var g_intPositionMax = 90;

// microBRICS2: 8-bit address, nibble element
var g_objMicro = { strName: 'microBRICS2', intBits: 4, intAddrBytes: 1, intSpace: 256, intRomElements: 512, intBlockMin: 32, intBlockMax: 128, intPadMax: 15, intPhCount: 2 };

// BRICS2: 16-bit address, byte element, Regime 1 Rule 3 (effective 64KB, window 64KB)
var g_objBrics = { strName: 'BRICS2', intBits: 8, intAddrBytes: 2, intSpace: 65536, intRomElements: 131072, intBlockMin: 128, intBlockMax: 512, intPadMax: 64, intPhCount: 1 };

// ---------------------------------------------------------------- private

function buildRom(objCfg_a, byKey_a, intByteOffset_a, intElements_a)
{
	var byRom = Buffer.alloc(intElements_a);
	var intByte = 0;
	var intI = 0;

	if (byKey_a.length === 0)
	{
		throw new Error('key file is empty');
	}

	if (objCfg_a.intBits === 8)
	{
		while (intI < intElements_a)
		{
			byRom[intI] = byKey_a[(intByteOffset_a + intI) % byKey_a.length];
			intI += 1;
		}
	}
	else
	{
		while (intI < intElements_a)
		{
			intByte = byKey_a[(intByteOffset_a + (intI >> 1)) % byKey_a.length];
			if ((intI & 1) === 0)
			{
				byRom[intI] = intByte >> 4;
			}
			else
			{
				byRom[intI] = intByte & 15;
			}
			intI += 1;
		}
	}

	return byRom;
}

function findAddress(objCfg_a, byRom_a, intOffset_a, intValue_a)
{
	// random starting place, walk forward round the end, first match is the address
	var intResult = -1;
	var intStart = randomInt(objCfg_a.intSpace);
	var intStep = 0;
	var intAddress = 0;

	while ((intStep < objCfg_a.intSpace) && (intResult < 0))
	{
		intAddress = (intStart + intStep) % objCfg_a.intSpace;
		if (byRom_a[intOffset_a + intAddress] === intValue_a)
		{
			intResult = intAddress;
		}
		intStep += 1;
	}

	return intResult;
}

function findBlockAddresses(objCfg_a, byRom_a, intOffset_a, byElements_a, intStart_a, intCount_a)
{
	var arrResult = [];
	var blnOk = true;
	var intAddress = 0;
	var intI = 0;

	while ((intI < intCount_a) && blnOk)
	{
		intAddress = findAddress(objCfg_a, byRom_a, intOffset_a, byElements_a[intStart_a + intI]);
		if (intAddress < 0)
		{
			blnOk = false;
		}
		else
		{
			arrResult.push(intAddress);
		}
		intI += 1;
	}

	if (!blnOk)
	{
		arrResult = null;
	}

	return arrResult;
}

function findHeaderAddress(objCfg_a, byRom_a, intValue_a)
{
	var intResult = findAddress(objCfg_a, byRom_a, 0, intValue_a);

	if (intResult < 0)
	{
		throw new Error(objCfg_a.strName + ': ROM has no element of value ' + intValue_a + ' for a header');
	}

	return intResult;
}

function fromElements(objCfg_a, arrElements_a)
{
	var arrBytes = [];
	var intI = 0;

	if (objCfg_a.intBits === 8)
	{
		arrBytes = arrElements_a;
	}
	else
	{
		while ((intI + 1) < arrElements_a.length)
		{
			arrBytes.push((arrElements_a[intI] << 4) | arrElements_a[intI + 1]);
			intI += 2;
		}
	}

	return Buffer.from(arrBytes);
}

function layerDecode(objCfg_a, byKey_a, byWire_a)
{
	var intA = objCfg_a.intAddrBytes;
	var intHeader = (objCfg_a.intPhCount + 6) * intA;
	var intFh = objCfg_a.intPhCount * intA;
	var byBase = buildRom(objCfg_a, byKey_a, 0, objCfg_a.intSpace);
	var byRom = null;
	var arrElements = [];
	var intPosition = 0;
	var intOffset = 0;
	var intSize = 0;
	var intNextOffset = 0;
	var intNextSize = 0;
	var intPos = 0;
	var intEnd = 0;
	var intCount = 0;
	var intI = 0;

	// a decode never refuses: whatever the key and the bytes, something comes out
	if (byWire_a.length >= intHeader)
	{
		if (objCfg_a.intPhCount === 2)
		{
			intPosition = (byBase[readAddress(objCfg_a, byWire_a, intA)] << objCfg_a.intBits) | byBase[readAddress(objCfg_a, byWire_a, 0)];
		}
		else
		{
			intPosition = byBase[readAddress(objCfg_a, byWire_a, 0)];
		}
		byRom = buildRom(objCfg_a, byKey_a, positionOffset(byKey_a, intPosition), objCfg_a.intRomElements);

		intOffset = (byRom[readAddress(objCfg_a, byWire_a, intFh + intA)] << objCfg_a.intBits) | byRom[readAddress(objCfg_a, byWire_a, intFh)];
		intSize = (byRom[readAddress(objCfg_a, byWire_a, intFh + (3 * intA))] << objCfg_a.intBits) | byRom[readAddress(objCfg_a, byWire_a, intFh + (2 * intA))];
		intPos = intHeader + byRom[readAddress(objCfg_a, byWire_a, intFh + (4 * intA))];
		intEnd = byWire_a.length - byRom[readAddress(objCfg_a, byWire_a, intFh + (5 * intA))];

		while ((intPos + (4 * intA)) <= intEnd)
		{
			intNextOffset = (byRom[readAddress(objCfg_a, byWire_a, intPos + intA)] << objCfg_a.intBits) | byRom[readAddress(objCfg_a, byWire_a, intPos)];
			intNextSize = (byRom[readAddress(objCfg_a, byWire_a, intPos + (3 * intA))] << objCfg_a.intBits) | byRom[readAddress(objCfg_a, byWire_a, intPos + (2 * intA))];
			intPos += 4 * intA;

			intCount = intSize;
			if (intCount > Math.floor((intEnd - intPos) / intA))
			{
				intCount = Math.floor((intEnd - intPos) / intA);
			}

			intI = 0;
			while (intI < intCount)
			{
				arrElements.push(byRom[intOffset + readAddress(objCfg_a, byWire_a, intPos + (intI * intA))]);
				intI += 1;
			}
			intPos += intCount * intA;

			intOffset = intNextOffset;
			intSize = intNextSize;
		}
	}

	return fromElements(objCfg_a, arrElements);
}

function layerEncode(objCfg_a, byKey_a, byMessage_a)
{
	var byBase = buildRom(objCfg_a, byKey_a, 0, objCfg_a.intSpace);
	var byRom = null;
	var byElements = toElements(objCfg_a, byMessage_a);
	var arrBlocks = [];
	var arrAddresses = null;
	var arrOut = [];
	var objBlock = null;
	var blnFound = false;
	var intPosition = 0;
	var intPhLow = 0;
	var intPhHigh = 0;
	var intTries = 0;
	var intDone = 0;
	var intSize = 0;
	var intOffset = 0;
	var intPrefix = g_intPadMin + randomInt(objCfg_a.intPadMax - g_intPadMin + 1);
	var intSuffix = g_intPadMin + randomInt(objCfg_a.intPadMax - g_intPadMin + 1);
	var intI = 0;
	var intJ = 0;

	// position header, dereferenced in the base ROM
	while (!blnFound && (intTries < 1000))
	{
		intPosition = g_intPositionMin + randomInt(g_intPositionMax - g_intPositionMin + 1);
		if (objCfg_a.intPhCount === 2)
		{
			intPhLow = findAddress(objCfg_a, byBase, 0, intPosition & 15);
			intPhHigh = findAddress(objCfg_a, byBase, 0, intPosition >> objCfg_a.intBits);
		}
		else
		{
			intPhLow = findAddress(objCfg_a, byBase, 0, intPosition);
			intPhHigh = 0;
		}
		if ((intPhLow >= 0) && (intPhHigh >= 0))
		{
			blnFound = true;
		}
		intTries += 1;
	}
	if (!blnFound)
	{
		throw new Error(objCfg_a.strName + ': base ROM cannot carry a position header - key file cannot be used');
	}

	byRom = buildRom(objCfg_a, byKey_a, positionOffset(byKey_a, intPosition), objCfg_a.intRomElements);

	// blocks: each its own offset and size
	while ((intDone < byElements.length) || (arrBlocks.length === 0))
	{
		intSize = objCfg_a.intBlockMin + randomInt(objCfg_a.intBlockMax - objCfg_a.intBlockMin + 1);
		if (intSize > (byElements.length - intDone))
		{
			intSize = byElements.length - intDone;
		}

		arrAddresses = null;
		intTries = 0;
		while ((arrAddresses === null) && (intTries < 2000))
		{
			intOffset = randomInt(objCfg_a.intSpace);
			arrAddresses = findBlockAddresses(objCfg_a, byRom, intOffset, byElements, intDone, intSize);
			intTries += 1;
		}
		if (arrAddresses === null)
		{
			throw new Error(objCfg_a.strName + ': ROM lacks a value this message needs');
		}

		arrBlocks.push({ intOffset: intOffset, intSize: intSize, arrAddresses: arrAddresses });
		intDone += intSize;
	}

	writeAddress(objCfg_a, arrOut, intPhLow);
	if (objCfg_a.intPhCount === 2)
	{
		writeAddress(objCfg_a, arrOut, intPhHigh);
	}
	writeValue(objCfg_a, byRom, arrOut, arrBlocks[0].intOffset);
	writeValue(objCfg_a, byRom, arrOut, arrBlocks[0].intSize);
	writeAddress(objCfg_a, arrOut, findHeaderAddress(objCfg_a, byRom, intPrefix));
	writeAddress(objCfg_a, arrOut, findHeaderAddress(objCfg_a, byRom, intSuffix));

	intI = 0;
	while (intI < intPrefix)
	{
		arrOut.push(randomInt(256));
		intI += 1;
	}

	intI = 0;
	while (intI < arrBlocks.length)
	{
		if ((intI + 1) < arrBlocks.length)
		{
			objBlock = arrBlocks[intI + 1];
			writeValue(objCfg_a, byRom, arrOut, objBlock.intOffset);
			writeValue(objCfg_a, byRom, arrOut, objBlock.intSize);
		}
		else
		{
			// final block: its NEXT values are unused noise
			intJ = 0;
			while (intJ < (4 * objCfg_a.intAddrBytes))
			{
				arrOut.push(randomInt(256));
				intJ += 1;
			}
		}

		intJ = 0;
		while (intJ < arrBlocks[intI].arrAddresses.length)
		{
			writeAddress(objCfg_a, arrOut, arrBlocks[intI].arrAddresses[intJ]);
			intJ += 1;
		}
		intI += 1;
	}

	intI = 0;
	while (intI < intSuffix)
	{
		arrOut.push(randomInt(256));
		intI += 1;
	}

	return Buffer.from(arrOut);
}

function listDirs(strDir_a)
{
	var arrResult = [];
	var arrNames = fs.readdirSync(strDir_a).sort();
	var intI = 0;

	while (intI < arrNames.length)
	{
		if (fs.statSync(path.join(strDir_a, arrNames[intI])).isDirectory())
		{
			arrResult.push(arrNames[intI]);
		}
		intI += 1;
	}

	return arrResult;
}

function listMailbox(strMailbox_a)
{
	var arrResult = [];
	var arrNames = fs.readdirSync(strMailbox_a);
	var intI = 0;

	while (intI < arrNames.length)
	{
		if (/\.z2$/.test(arrNames[intI]))
		{
			arrResult.push({ strName: arrNames[intI], intTime: fs.statSync(path.join(strMailbox_a, arrNames[intI])).mtimeMs });
		}
		intI += 1;
	}

	arrResult.sort(function(objA_a, objB_a)
	{
		return objA_a.intTime - objB_a.intTime;
	});

	return arrResult;
}

function positionOffset(byKey_a, intPosition_a)
{
	// divide first, then multiply; buildRom wraps
	return Math.floor(byKey_a.length / 100) * intPosition_a;
}

function printable(byData_a)
{
	var strResult = '';
	var intI = 0;

	while (intI < byData_a.length)
	{
		if ((byData_a[intI] >= 32) && (byData_a[intI] < 127))
		{
			strResult += String.fromCharCode(byData_a[intI]);
		}
		else
		{
			strResult += '.';
		}
		intI += 1;
	}

	return strResult;
}

function printableRatio(byData_a)
{
	var intGood = 0;
	var intI = 0;
	var numResult = 0;

	while (intI < byData_a.length)
	{
		if ((byData_a[intI] >= 32) && (byData_a[intI] < 127))
		{
			intGood += 1;
		}
		intI += 1;
	}
	if (byData_a.length > 0)
	{
		numResult = intGood / byData_a.length;
	}

	return numResult;
}

function randomHex(intDigits_a)
{
	var strResult = '';
	var intI = 0;

	while (intI < intDigits_a)
	{
		strResult += '0123456789abcdef'.charAt(randomInt(16));
		intI += 1;
	}

	return strResult;
}

function randomInt(intRange_a)
{
	// no CSPRNG required: selects among addresses / sizes only
	return Math.floor(Math.random() * intRange_a);
}

function readAddress(objCfg_a, byWire_a, intPos_a)
{
	var intResult = byWire_a[intPos_a];

	if (objCfg_a.intAddrBytes === 2)
	{
		intResult = intResult | (byWire_a[intPos_a + 1] << 8);
	}

	return intResult;
}

function toElements(objCfg_a, byMessage_a)
{
	var byResult = null;
	var intI = 0;

	if (objCfg_a.intBits === 8)
	{
		byResult = byMessage_a;
	}
	else
	{
		byResult = Buffer.alloc(byMessage_a.length * 2);
		while (intI < byMessage_a.length)
		{
			byResult[intI * 2] = byMessage_a[intI] >> 4;
			byResult[(intI * 2) + 1] = byMessage_a[intI] & 15;
			intI += 1;
		}
	}

	return byResult;
}

function writeAddress(objCfg_a, arrOut_a, intAddress_a)
{
	// little-endian like every address
	arrOut_a.push(intAddress_a & 255);
	if (objCfg_a.intAddrBytes === 2)
	{
		arrOut_a.push(intAddress_a >> 8);
	}
}

function writeValue(objCfg_a, byRom_a, arrOut_a, intValue_a)
{
	// a composed value: low address, then high address
	writeAddress(objCfg_a, arrOut_a, findHeaderAddress(objCfg_a, byRom_a, intValue_a & ((1 << objCfg_a.intBits) - 1)));
	writeAddress(objCfg_a, arrOut_a, findHeaderAddress(objCfg_a, byRom_a, intValue_a >> objCfg_a.intBits));
}

// ---------------------------------------------------------------- public

function decode(byInnerKey_a, byOuterKey_a, intSwap_a, byWire_a)
{
	return layerDecode(g_objMicro, ride(byInnerKey_a, intSwap_a), layerDecode(g_objBrics, ride(byOuterKey_a, intSwap_a), byWire_a));
}

function encode(byInnerKey_a, byOuterKey_a, intSwap_a, byMessage_a)
{
	return layerEncode(g_objBrics, ride(byOuterKey_a, intSwap_a), layerEncode(g_objMicro, ride(byInnerKey_a, intSwap_a), byMessage_a));
}

function main(arrArgs_a)
{
	var strCommand = arrArgs_a[0];
	var arrFiles = null;
	var arrConvs = null;
	var arrOut = [];
	var objEntry = null;
	var objBest = null;
	var byWire = null;
	var byData = null;
	var byInner = null;
	var byOuter = null;
	var strName = '';
	var intMaxSwap = 0;
	var intSwap = 0;
	var intI = 0;
	var intJ = 0;
	var numRatio = 0;

	if (strCommand === 'post')
	{
		// post <convdir> <swap> <mailboxdir> <messagefile>
		byWire = encode(fs.readFileSync(path.join(arrArgs_a[1], 'inner.jpg')), fs.readFileSync(path.join(arrArgs_a[1], 'outer.jpg')), parseInt(arrArgs_a[2], 10), fs.readFileSync(arrArgs_a[4]));
		strName = randomHex(12) + '.z2';
		fs.writeFileSync(path.join(arrArgs_a[3], strName), byWire);
		console.log(JSON.stringify({ file: strName, swap: parseInt(arrArgs_a[2], 10), rideShift: rideShift(parseInt(arrArgs_a[2], 10)), wireBytes: byWire.length }));
	}
	else if (strCommand === 'read')
	{
		// read <mailboxdir> <keysdir> <maxswap>
		// every wire file, every conversation held, every swap 0..maxswap.
		// The scheme gives no pass / fail; this command only reports the swap whose decode is most printable.
		arrFiles = listMailbox(arrArgs_a[1]);
		arrConvs = listDirs(arrArgs_a[2]);
		intMaxSwap = parseInt(arrArgs_a[3], 10);
		while (intI < arrFiles.length)
		{
			byWire = fs.readFileSync(path.join(arrArgs_a[1], arrFiles[intI].strName));
			objEntry = { order: intI + 1, file: arrFiles[intI].strName, time: new Date(arrFiles[intI].intTime).toISOString().substring(11, 23), wireBytes: byWire.length, decodes: [] };
			intJ = 0;
			while (intJ < arrConvs.length)
			{
				byInner = fs.readFileSync(path.join(arrArgs_a[2], arrConvs[intJ], 'inner.jpg'));
				byOuter = fs.readFileSync(path.join(arrArgs_a[2], arrConvs[intJ], 'outer.jpg'));
				objBest = { conversation: arrConvs[intJ], swap: -1, printable: 0, bytes: 0, text: '' };
				intSwap = 0;
				while (intSwap <= intMaxSwap)
				{
					byData = decode(byInner, byOuter, intSwap, byWire);
					numRatio = printableRatio(byData);
					if (numRatio > objBest.printable)
					{
						objBest.swap = intSwap;
						objBest.printable = Math.round(numRatio * 100) / 100;
						objBest.bytes = byData.length;
						objBest.text = printable(byData).substring(0, 600);
					}
					intSwap += 1;
				}
				if (objBest.printable < 0.95)
				{
					objBest.text = '(no swap 0..' + intMaxSwap + ' gave a printable decode; best was ' + objBest.printable + ')';
					objBest.swap = -1;
				}
				objEntry.decodes.push(objBest);
				intJ += 1;
			}
			arrOut.push(objEntry);
			intI += 1;
		}
		console.log(JSON.stringify(arrOut, null, 1));
	}
	else
	{
		console.log('usage: post <convdir> <swap> <mailbox> <msgfile> | read <mailbox> <keysdir> <maxswap>');
	}
}

function ride(byKey_a, intSwap_a)
{
	// the key file ridden on pi: its origin moved by the number read from pi at this swap
	var intShift = rideShift(intSwap_a) % byKey_a.length;

	return Buffer.concat([byKey_a.slice(intShift), byKey_a.slice(0, intShift)]);
}

function rideShift(intSwap_a)
{
	// swap n reads digits n .. n+3 of pi (3141, 1415, 4159, ...): one digit along per swap
	return parseInt(g_strPi.substr(intSwap_a % (g_strPi.length - g_intRideDigits), g_intRideDigits), 10);
}

module.exports = { decode: decode, encode: encode, layerDecode: layerDecode, layerEncode: layerEncode, objBrics: g_objBrics, objMicro: g_objMicro, ride: ride, rideShift: rideShift };

if (require.main === module)
{
	main(process.argv.slice(2));
}
