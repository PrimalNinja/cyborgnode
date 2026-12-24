// cnode interop check - reference side. M's scheme built from the JavaScript references:
// Rolling Hash 2 (rh2.js, 64-bit, reverse walk) as the tamperproof check, then the two
// layers from z2.js (microBRICS2 inside BRICS2), without the pi ride.
// usage: node ref.js enc <inner.key> <outer.key> <message> <stored-out>
//        node ref.js dec <inner.key> <outer.key> <stored> <message-out>     (exit 1 if the check fails)
// ES5 only.

var fs = require('fs');
var path = require('path');
var z2 = require(path.join(__dirname, 'z2.js'));
var rh2 = require(path.join(__dirname, 'rh2.js'));

function main(arrArgs_a)
{
	var byInner = fs.readFileSync(arrArgs_a[1]);
	var byOuter = fs.readFileSync(arrArgs_a[2]);
	var byIn = fs.readFileSync(arrArgs_a[3]);
	var byPlain = null;
	var byOut = null;
	var intResult = 0;

	if (arrArgs_a[0] === 'enc')
	{
		byPlain = Buffer.concat([rh2.bytes(byIn, 64, false), byIn]);
		byOut = z2.layerEncode(z2.objBrics, byOuter, z2.layerEncode(z2.objMicro, byInner, byPlain));
	}
	else
	{
		byPlain = z2.layerDecode(z2.objMicro, byInner, z2.layerDecode(z2.objBrics, byOuter, byIn));
		if ((byPlain.length >= 8) && rh2.verify(byPlain.slice(8), byPlain.slice(0, 8), 64, false))
		{
			byOut = byPlain.slice(8);
		}
		else
		{
			intResult = 1;
		}
	}

	if (byOut !== null)
	{
		fs.writeFileSync(arrArgs_a[4], byOut);
	}

	return intResult;
}

process.exitCode = main(process.argv.slice(2));
